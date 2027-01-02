// Input routing: the context's event queue, hit-testing, hover, pointer capture and bubbling.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#include "animation_detail.hpp"
#include "tree_detail.hpp"
#include "dock_detail.hpp"
#include "gamepad_state.hpp"
#include "gesture_arena.hpp"
#include "hold_hook.hpp"
#include "press_hook.hpp"
#include "scroll_motion_hook.hpp"
#include "toast_detail.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/native_dialog.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/item_view.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/scroll_area.hpp"

namespace wb {

using detail::within;

namespace {

// Disabled widgets are hit (they block what is underneath) but are never targets.
Widget* enabledOrNull(Widget* w) { return w && w->enabled() ? w : nullptr; }

std::uint32_t buttonBit(int button) {
    return std::uint32_t{1} << (button < 0 ? 0 : button > 31 ? 31 : button);
}

}  // namespace

void Context::queueKeptInput(WindowId window, Event e) {
    queueEvent(window, std::move(e));
    eventQueue_.back().kept = true;
}

void Context::queueOwnPointer(WindowId window, const PointerEvent& e) {
    queueEvent(window, e);
    eventQueue_.back().own = true;
}

Modifiers Context::heldModifiers() const {
    Modifiers m = heldMods_;
    m.primary = primaryModifier(m, appleModifiers_);
    return m;
}

void Context::queueEvent(WindowId window, Event e) {
    // The value is clamped here, once, so no widget sees NaN or an out-of-range axis.
    if (auto* a = std::get_if<GamepadAxisEvent>(&e)) {
        const bool trigger = a->axis == GamepadAxis::LeftTrigger || a->axis == GamepadAxis::RightTrigger;
        if (std::isnan(a->value)) a->value = 0;
        else a->value = std::clamp(a->value, trigger ? 0.0f : -1.0f, 1.0f);
    }
    eventQueue_.push_back({window, std::move(e)});
}

struct Context::PadRouter final : detail::GamepadState::Router {
    Context& ctx;
    explicit PadRouter(Context& c) : ctx(c) {}
    void route(WindowId window, const GamepadEvent& e) override { ctx.routePadEvent(window, e); }
};

// A synthesised or repeated event: the pad's window (the one its last event was addressed to),
// else the first. It is not a real event, so it skips the family check and the held-state notes.
// An input redirect (redirectInput) takes it wherever the pad's window is.
void Context::routePadEvent(WindowId window, const GamepadEvent& e) {
    Window* target = inputRedirect_;
    if (!target) {
        auto it = std::find_if(windowPtrs_.begin(), windowPtrs_.end(), [&](Window* w) { return w->id() == window; });
        if (it == windowPtrs_.end()) it = windowPtrs_.begin();
        if (it == windowPtrs_.end()) return;
        target = *it;
    }
    // Over a blocked window nothing presses or repeats; a direction let go still goes up.
    if (e.down && std::any_of(windowPtrs_.begin(), windowPtrs_.end(), [&](const Window* w) {
            return (w == target || w->id() == window) && !w->inputBlocks_.empty();
        }))
        return;
    DispatchGuard guard(*this);
    target->routeKeyboard(Event{e});
}

void Context::pollGamepads() {
    // The touch controls first, so the virtual pad events they queue (a stick's axes) reach the
    // stick synthesis below in this update.
    if (pollTouch()) routeEvents();
    PadRouter router{*this};
    gamepadState_->poll(time_, router);
    routeEvents();  // what the synthesised events' handlers queued
}

void Context::setNavRepeat(double delaySeconds, double intervalSeconds) {
    gamepadState_->setRepeat(delaySeconds, intervalSeconds);
}

void Context::keyboardFocusLost() {
    // Before the key-ups at the end: the platform made them up because the focus went.
    auto at = eventQueue_.end();
    while (at != eventQueue_.begin()) {
        const Event* e = std::get_if<Event>(&std::prev(at)->event);
        const KeyEvent* k = e ? std::get_if<KeyEvent>(e) : nullptr;
        if (!k || k->down) break;
        --at;
    }
    eventQueue_.insert(at, QueuedEvent{WindowId{}, KeyboardFocus{false}});
}

void Context::keyboardFocusGained() { eventQueue_.push_back({WindowId{}, KeyboardFocus{true}}); }

void Context::queueGamepadDevice(GamepadDeviceEvent e) { eventQueue_.push_back({WindowId{}, std::move(e)}); }

void Context::routeGamepadDevice(GamepadDeviceEvent& e) {
    if (e.gamepadId == kVirtualGamepadId) return;
    auto it = std::find_if(gamepads_.begin(), gamepads_.end(), [&](const GamepadInfo& g) { return g.id == e.gamepadId; });
    if (e.connected) {
        if (it != gamepads_.end()) {
            it->type = e.type;
            it->name = std::move(e.name);
            return;
        }
        gamepads_.push_back({e.gamepadId, e.type, std::move(e.name), -1});
        const GamepadInfo info = gamepads_.back();  // a handler may queue and change the vector
        gamepadConnected.emit(info);
    } else if (it != gamepads_.end()) {
        gamepads_.erase(it);
        if (activeGamepad_ == e.gamepadId) activeGamepad_.reset();  // silently (activeGamepad)
        std::erase_if(captureSwallow_, [&](const CaptureSwallow& s) {
            return (s.kind == CaptureSwallow::Kind::Button || s.kind == CaptureSwallow::Kind::Axis) &&
                   s.pad == e.gamepadId;
        });
        PadRouter router{*this};
        gamepadState_->release(e.gamepadId, router);  // held directions and triggers go up first
        gamepadDisconnected.emit(e.gamepadId);
    }
}

void Context::noteActiveGamepad(int id) {
    if (id == kVirtualGamepadId || activeGamepad_ == id) return;
    activeGamepad_ = id;
    activeGamepadChanged.emit(id);
}

bool Context::rumble(int gamepadId, float low, float high, double seconds) {
    if (!platform_ || gamepadId == kVirtualGamepadId) return false;
    if (std::none_of(gamepads_.begin(), gamepads_.end(), [&](const GamepadInfo& g) { return g.id == gamepadId; }))
        return false;
    const auto unit = [](float v) { return std::isnan(v) ? 0.0f : std::clamp(v, 0.0f, 1.0f); };
    const double s = std::isnan(seconds) ? 0.0 : std::clamp(seconds, 0.0, 10.0);
    const auto ms = static_cast<std::uint32_t>(std::lround(s * 1000.0));
    return platform_->rumbleGamepad(gamepadId, unit(low), unit(high), ms);
}

void Context::setGamepadPlayer(int gamepadId, int player) {
    if (gamepadId == kVirtualGamepadId) return;
    if (player < 0) player = -1;
    auto it = std::find_if(gamepads_.begin(), gamepads_.end(), [&](const GamepadInfo& g) { return g.id == gamepadId; });
    if (it == gamepads_.end() || it->player == player) return;
    int moved = 0;  // the pad the player leaves, if any
    bool hadOther = false;
    if (player >= 0)
        for (GamepadInfo& g : gamepads_)
            if (g.player == player) {
                g.player = -1;
                moved = g.id;
                hadOther = true;
            }
    it->player = player;
    if (!platform_) return;
    if (hadOther) platform_->setGamepadPlayer(moved, -1);
    platform_->setGamepadPlayer(gamepadId, player);
}

std::optional<int> Context::gamepadForPlayer(int player) const {
    if (player < 0) return std::nullopt;
    for (const GamepadInfo& g : gamepads_)
        if (g.player == player) return g.id;
    return std::nullopt;
}

void Context::setInputFamily(InputFamily f) {
    mouseTravel_ = 0;  // travel counts from the last time the family left KeyboardMouse
    if (f == inputFamily_) return;
    inputFamily_ = f;
    // Held touch controls let go before anyone hears of the switch (TouchControls hides).
    if (f != InputFamily::Touch) releaseTouch();
    requestRedraw();  // every window: redraw is context-wide
    inputFamilyChanged.emit(f);
}

namespace {

// The family a pad's buttons and axes stand for.
InputFamily padFamily(std::span<const GamepadInfo> pads, int id) {
    for (const GamepadInfo& g : pads)
        if (g.id == id) return detail::padTypeFamily(g.type);
    return InputFamily::Gamepad;
}

// The events Context::redirectInput sends to its window: keyboard, text and gamepad input.
bool redirectable(const Event& e) {
    return std::holds_alternative<KeyEvent>(e) || std::holds_alternative<TextInputEvent>(e) ||
           std::holds_alternative<TextEditingEvent>(e) || std::holds_alternative<GamepadEvent>(e) ||
           std::holds_alternative<GamepadAxisEvent>(e);
}

// Modifiers::primary by the Context's Apple setting at delivery, whatever was queued.
void fillPrimary(Event& e, bool apple) {
    if (auto* k = std::get_if<KeyEvent>(&e)) k->mods.primary = primaryModifier(k->mods, apple);
    else if (auto* p = std::get_if<PointerEvent>(&e)) p->mods.primary = primaryModifier(p->mods, apple);
}

constexpr float kStickSwitch = 0.5f;
constexpr float kMouseSwitchTravel = 8.0f;  // layout units

}  // namespace

void Window::noteInputFamily(const Event& e, float toLayout) {
    Context& c = *ctx_;
    std::visit([&](const auto& ev) {
        using T = std::decay_t<decltype(ev)>;
        if constexpr (std::is_same_v<T, GamepadEvent>) {
            if (ev.down && !ev.repeat && ev.gamepadId != kVirtualGamepadId) {
                c.setInputFamily(padFamily(c.gamepads(), ev.gamepadId));
                c.noteActiveGamepad(ev.gamepadId);
            }
        } else if constexpr (std::is_same_v<T, GamepadAxisEvent>) {
            if (ev.gamepadId != kVirtualGamepadId && std::fabs(ev.value) >= kStickSwitch) {
                c.setInputFamily(padFamily(c.gamepads(), ev.gamepadId));
                c.noteActiveGamepad(ev.gamepadId);
            }
        } else if constexpr (std::is_same_v<T, PointerEvent>) {
            if (ev.type == PointerType::Mouse) {
                if (ev.action == PointerAction::Down) {
                    c.setInputFamily(InputFamily::KeyboardMouse);
                } else if (ev.action == PointerAction::Move) {
                    const Vec2 p = ev.pos * toLayout;
                    const bool counts = c.inputFamily() != InputFamily::KeyboardMouse && c.haveLastMouse_;
                    const Vec2 d = p - c.lastMouse_;
                    c.lastMouse_ = p;
                    c.haveLastMouse_ = true;
                    if (counts) {
                        c.mouseTravel_ += std::sqrt(d.x * d.x + d.y * d.y);
                        if (c.mouseTravel_ >= kMouseSwitchTravel) c.setInputFamily(InputFamily::KeyboardMouse);
                    }
                }
            } else if (ev.action == PointerAction::Down) {
                c.setInputFamily(InputFamily::Touch);
            }
        } else if constexpr (std::is_same_v<T, ScrollEvent>) {
            c.setInputFamily(InputFamily::KeyboardMouse);
        } else if constexpr (std::is_same_v<T, KeyEvent>) {
            // Back and unmapped keys (headset and media buttons, OEM keys) never switch, nor does a
            // modifier, Caps Lock or Num Lock alone.
            if (!ev.down || ev.repeat || ev.key == Key::Back || detail::doesNothingAlone(ev.key)) return;
            // From the soft keyboard: the user is still touching.
            if (c.inputFamily() == InputFamily::Touch && focused_ && focused_->acceptsTextInput()) return;
            c.setInputFamily(InputFamily::KeyboardMouse);
        }
    }, e);
}

void Context::routeEvents() {
    // Up to 8 passes: events queued while routing are routed in this same update. Both vectors
    // keep their capacity.
    for (int pass = 0; pass < 8 && !eventQueue_.empty(); ++pass) {
        routing_.clear();
        routing_.swap(eventQueue_);
        std::size_t i = 0;
        bool looking = false;  // event i waits while a capture ends before it
        try {
            for (; i < routing_.size(); ++i) {
                if (auto* d = std::get_if<GamepadDeviceEvent>(&routing_[i].event)) {
                    DispatchGuard guard(*this);
                    routeGamepadDevice(*d);
                    continue;
                }
                if (const auto* focus = std::get_if<KeyboardFocus>(&routing_[i].event)) {
                    focusReturning_ = focus->gained;
                    if (!focus->gained && capture_) capture_->modifier.reset();
                    continue;
                }
                // A capture whose button went out of reach ends first (user code), so that the event goes
                // where it belongs.
                looking = true;
                checkCaptureOwner();
                looking = false;
                fillPrimary(std::get<Event>(routing_[i].event), appleModifiers_);
                // Before noteForCapture, which then finds the modifiers it has.
                if (routing_[i].own) std::get<PointerEvent>(std::get<Event>(routing_[i].event)).mods = heldModifiers();
                noteForCapture(std::get<Event>(routing_[i].event));
                if (auto* s = std::get_if<ScrollEvent>(&std::get<Event>(routing_[i].event))) s->mods = heldModifiers();
                auto it = std::find_if(windowPtrs_.begin(), windowPtrs_.end(),
                                       [&](Window* w) { return w->id() == routing_[i].window; });
                if (routing_[i].kept) {  // the family only, where the event itself would set it
                    if (it == windowPtrs_.end()) continue;
                    const Event& ev = std::get<Event>(routing_[i].event);
                    Window* const target = inputRedirect_ && redirectable(ev) ? inputRedirect_ : *it;
                    DispatchGuard guard(*this);
                    if ((*it)->inputBlocks_.empty() && target->inputBlocks_.empty())
                        target->noteInputFamily(ev, 1.0f / userScale());
                    continue;
                }
                if (it == windowPtrs_.end()) {
                    // So does the up of a press on a disabled widget of it (deadPresses_).
                    if (const auto* p = std::get_if<PointerEvent>(&std::get<Event>(routing_[i].event));
                        p && (p->action == PointerAction::Up || p->action == PointerAction::Cancel))
                        std::erase_if(deadPresses_, [&](const DeadPress& d) {
                            return !d.world && d.key == Window::PointerKey{p->type, p->pointerId};
                        });
                    // The window is gone, but the up that ends a swallowed press (or a swallowed
                    // axis's release, or a taken key's text) still clears its swallow.
                    if (!captureSwallow_.empty() || swallowText_) {
                        DispatchGuard guard(*this);
                        captureEvent(std::get<Event>(routing_[i].event), nullptr);
                    }
                    continue;
                }
                Event& ev = std::get<Event>(routing_[i].event);
                Window* const target = inputRedirect_ && redirectable(ev) ? inputRedirect_ : *it;
                // Removals and window destruction requested by handlers apply after each event,
                // so the next event never sees a widget that is waiting to be removed.
                DispatchGuard guard(*this);
                // A system dialog is open over the window (detail::InputBlockHook).
                if (!(*it)->inputBlocks_.empty() || !target->inputBlocks_.empty()) {
                    // The way out of a system dialog that never answers.
                    if (const auto* k = std::get_if<KeyEvent>(&ev);
                        k && k->down && !k->repeat && k->key == Key::Escape &&
                        ((*it)->escapeInputBlock() || (target != *it && target->escapeInputBlock())))
                        continue;
                    if (captureEvent(ev, nullptr)) continue;
                    std::optional<Event> rest = target->letGoOf(ev);
                    if (!rest) continue;
                    ev = *std::move(rest);
                }
                // An input capture takes it first (captureNextInput); the family still follows it.
                if ((capture_ || !captureSwallow_.empty() || swallowText_ || time_ < wheelSwallowUntil_) &&
                    captureEvent(ev, target)) {
                    target->noteInputFamily(ev, 1.0f / userScale());
                    continue;
                }
                target->routeEvent(ev, (*it)->id());
                // The hover signals this event caused, in its scope (removals still wait).
                for (std::size_t k = 0; k < windowPtrs_.size(); ++k) windowPtrs_[k]->emitHoverSignals();
            }
        } catch (...) {
            eventQueue_.insert(eventQueue_.begin(),
                               std::make_move_iterator(routing_.begin() + static_cast<std::ptrdiff_t>(i) +
                                                       (looking ? 0 : 1)),
                               std::make_move_iterator(routing_.end()));
            routing_.clear();
            throw;
        }
        routing_.clear();
    }
    focusReturning_ = false;
}

std::optional<Event> Window::letGoOf(const Event& e) {
    if (const auto* p = std::get_if<PointerEvent>(&e)) {
        const bool ends = p->action == PointerAction::Up || p->action == PointerAction::Cancel;
        // Only the end of a press from before the block, whose capture it dropped.
        if (ends && findCapture({p->type, p->pointerId}) == captures_.end()) {
            ctx_->deadPress(*this, *p);  // one on a disabled widget ends too
            return std::nullopt;
        }
        if (!ends && p->action != PointerAction::Leave) return std::nullopt;
        return e;
    }
    if (const auto* k = std::get_if<KeyEvent>(&e)) return k->down ? std::nullopt : std::optional(e);
    if (const auto* g = std::get_if<GamepadEvent>(&e)) return g->down ? std::nullopt : std::optional(e);
    if (const auto* a = std::get_if<GamepadAxisEvent>(&e)) return Event{GamepadAxisEvent{a->axis, 0.0f, a->gamepadId}};
    // An empty composition ends one that was going on.
    if (const auto* t = std::get_if<TextEditingEvent>(&e); t && t->utf8.empty()) return e;
    return std::nullopt;
}

bool detail::InputBlockHook::blocked(const Window& w) { return !w.inputBlocks_.empty(); }

bool Window::escapeInputBlock() {
    for (auto it = inputBlocks_.rbegin(); it != inputBlocks_.rend(); ++it) {
        if (!it->onEscape) continue;
        const std::function<void()> fn = it->onEscape;  // it may release its block
        fn();
        return true;
    }
    return false;
}

void detail::InputBlockHook::block(Window& w, std::shared_ptr<void> owner, std::function<void()> onEscape) {
    if (!owner) return;
    w.inputBlocks_.push_back({std::move(owner), std::move(onEscape)});
    w.hideHoverTooltip();
    w.disarmTouchHolds();
    if (w.gestureArena_) {
        w.gestureArena_->dropIn(*w.rootPtr_, false);
        w.gestureArena_->dropIn(*w.overlayPtr_, false);
    }
    w.dropCapturesIn(*w.rootPtr_);
    w.dropCapturesIn(*w.overlayPtr_);
    w.dropTouchScrolls();
    w.rehoverOnRelease_.reset();  // the release of a press from before hovers nothing
    w.setHover(nullptr, {});
    w.ctx_->requestRedraw();
    w.ctx_->dragWindowBlocked(w);  // last: user code
}

void detail::InputBlockHook::release(Window& w, const void* owner) {
    const auto it = std::find_if(w.inputBlocks_.begin(), w.inputBlocks_.end(),
                                 [&](const Window::InputBlock& b) { return b.owner.get() == owner; });
    if (it == w.inputBlocks_.end()) return;
    const Window::InputBlock kept = std::move(*it);  // destroyed last: it may hold user code
    w.inputBlocks_.erase(it);
    w.hoverDirty_ = true;  // the pointer may still be over it
    w.ctx_->requestRedraw();
}

// Pointer and scroll positions arrive in platform logical units; they are converted to layout
// units (divided by userScale) before hit-testing and dispatch.
void Window::routeEvent(const Event& e, WindowId padWindow) {
    const float toLayout = 1.0f / ctx_->userScale();
    noteInputFamily(e, toLayout);
    std::visit([this, toLayout, padWindow](const auto& ev) {
        using T = std::decay_t<decltype(ev)>;
        if constexpr (std::is_same_v<T, PointerEvent>) {
            PointerEvent scaled = ev;
            scaled.pos = ev.pos * toLayout;
            routePointer(scaled);
        } else if constexpr (std::is_same_v<T, ScrollEvent>) {
            ScrollEvent scaled = ev;
            scaled.pos = ev.pos * toLayout;
            hideHoverTooltip();
            if (Widget* t = hitTest(scaled.pos, PointerType::Mouse)  /* a wheel */) {
                if (t->enabled()) dispatch(t, scaled);
                else scrollAround(*t, scaled);
            }
        } else if constexpr (std::is_same_v<T, OsDropEvent>) {
            // Files or text dragged in from the OS: the drag session's, never a widget's.
            OsDropEvent scaled = ev;
            scaled.pos = ev.pos * toLayout;
            ctx_->dragOs(*this, scaled);
        } else if constexpr (std::is_same_v<T, GamepadAxisEvent>) {
            // An axis nobody consumed drives the stick and trigger synthesis.
            // A consumed one counts as centred, so a held direction can release but never press.
            if (!routeGamepadAxis(ev)) {
                ctx_->gamepadState_->noteAxis(ev, padWindow);
            } else {
                GamepadAxisEvent centred = ev;
                centred.value = 0;
                ctx_->gamepadState_->noteAxis(centred, padWindow);
            }
        } else if constexpr (std::is_same_v<T, GamepadEvent>) {
            if (ctx_->gamepadState_->noteButton(ev, padWindow, ctx_->time_)) routeKeyboard(ev);
        } else {
            routeKeyboard(ev);  // key, text and gamepad events go to the focused widget
        }
    }, e);
}

// The overlay first: it is not hit-test visible, so where no popup is, the root is tested.
// While a modal is set, a hit outside its region is no hit.
Widget* Window::hitTest(Vec2 p, PointerType type, const Widget* skip) const {
    Widget* hit = hitTest(*overlayPtr_, p, type, skip);
    if (!hit) hit = hitTest(*rootPtr_, p, type, skip);
    if (hit && !modals_.empty() && !inModalRegion(*hit, true)) return nullptr;
    return hit;
}

// The topmost widget containing p: children last-to-first, then the widget itself. p arrives in
// the frame of w's parent and is mapped into w's own frame by w's inverse transform (one
// inversion per visited transformed widget) before the clip, claimsPointerAt and bounds tests.
Widget* Window::hitTest(Widget& w, Vec2 p, PointerType type, const Widget* skip) {
    // Nothing under a hidden (or input-excluded) widget is hit.
    if (!w.visible_ || w.inputExcluded_ || &w == skip) return nullptr;
    if (w.visual_ && !w.visual_->transform.isIdentity()) {
        const std::optional<Affine2> inv = detail::invertCounted(w.visual_->transform.matrix(w.bounds_));
        if (!inv) return nullptr;  // a singular transform is never hit, nor is its subtree
        p = inv->map(p);
    }
    const bool clips = w.clipsChildren();
    if (clips && !w.bounds_.contains(p)) return nullptr;
    if (w.hitTestVisible_ && w.bounds_.contains(p) && w.claimsPointerAt(p, type)) return &w;
    if (!clips || w.childClipRect().contains(p)) {
        for (auto it = w.children_.rbegin(); it != w.children_.rend(); ++it)
            if (Widget* hit = hitTest(**it, p, type, skip)) return hit;
        // No child holds p by its real bounds: the children with a hit slop come before w and
        // everything beneath it (Widget::setHitSlop). Only where a child has one.
        if (w.visual_ && w.visual_->slopChildren > 0)
            if (Widget* hit = slopChild(w, p, skip)) return hit;
    }
    return w.hitTestVisible_ && w.bounds_.contains(p) ? &w : nullptr;
}

Widget* Window::slopChild(Widget& w, Vec2 p, const Widget* skip) {
    Widget* best = nullptr;
    float bestDist = std::numeric_limits<float>::infinity();
    // Topmost first, so only a strictly nearer one replaces it.
    for (auto it = w.children_.rbegin(); it != w.children_.rend(); ++it) {
        Widget& c = **it;
        const detail::WidgetVisual* v = c.visual_.get();
        if (!v || v->hitSlop == Insets{} || !c.visible_ || c.inputExcluded_ || &c == skip || !c.hitTestVisible_)
            continue;
        Vec2 q = p;
        if (!v->transform.isIdentity()) {
            const std::optional<Affine2> inv = detail::invertCounted(v->transform.matrix(c.bounds_));
            if (!inv) continue;
            q = inv->map(p);
        }
        const Insets s = v->hitSlop;
        const Rect b = c.bounds_;
        const Rect grown{b.x - s.left, b.y - s.top, b.w + s.left + s.right, b.h + s.top + s.bottom};
        if (!grown.contains(q) || !c.enabled()) continue;
        const float dx = std::max({b.x - q.x, 0.f, q.x - (b.x + b.w)});
        const float dy = std::max({b.y - q.y, 0.f, q.y - (b.y + b.h)});
        const float d = dx * dx + dy * dy;
        if (d < bestDist) {
            best = &c;
            bestDist = d;
        }
    }
    return best;
}

bool Window::dispatch(Widget* target, const Event& e) { return dispatchConsumer(target, e) != nullptr; }

Widget* Window::dispatchConsumer(Widget* target, const Event& e) {
    Window* const win = target ? target->window_ : nullptr;
    const bool transformed = target && detail::chainTransformed(*target);
    for (Widget* w = target; w; w = w->parent_) {
        // A handler moved the chain to another window (Widget::moveTo): the event belongs to
        // the old window (its coordinates are the old window's), so it bubbles no further.
        if (w->window_ != win) return nullptr;
        if (!w->enabled()) return nullptr;  // a handler may have disabled the rest of the chain
        // Positions in w's own frame; an untransformed target chain (so every ancestor's) passes
        // the event as it is, with one walk per dispatch.
        if (transformed ? detail::handleInFrame(*w, e) : w->handleEvent(e)) return w;
    }
    return nullptr;
}

std::vector<Window::PointerCapture>::iterator Window::findCapture(PointerKey k) {
    return std::find_if(captures_.begin(), captures_.end(),
                        [&](const PointerCapture& c) { return c.pointer == k; });
}

void Window::setHover(Widget* w, PointerKey k, const Widget* dying) {
    changeHover(w, k, dying);
    setTooltipTarget(w, k);
}

void Window::hoverHit(Widget* hit, PointerKey k) {
    changeHover(enabledOrNull(hit), k, nullptr);
    setTooltipTarget(hit, k);
}

void Window::changeHover(Widget* w, PointerKey k, const Widget* dying) {
    hoverOwner_ = w ? std::optional(k) : std::nullopt;
    if (hover_ == w) return;
    Widget* const old = hover_;
    if (hover_) hover_->setStateFlag(WidgetState::Hovered, false);
    hover_ = w;
    if (hover_) hover_->setStateFlag(WidgetState::Hovered, true);
    // Hover feedback: a mouse or pen entering, from outside it, a widget that takes activation,
    // because the pointer moved (not content moved under a resting pointer: refreshHover).
    // Queued (no user code here: the destruction path reaches this), emitted by emitHoverSignals.
    if (w && k.type != PointerType::Touch && !dying && !hoverRefreshing_ && w->takesActivation() && w->enabled() &&
        !within(old, *w) && ctx_->feedback.size() != 0) {
        try {
            hoverFeedback_.push_back(w);
        } catch (...) {
            // Out of memory on a path that must not throw: the feedback is lost.
        }
    }
    // hoverWithinChanged on the two ancestor-or-self chains below their nearest common ancestor,
    // innermost first. No allocation: the destruction path reaches this.
    {
        auto depth = [](const Widget* x) {
            std::size_t d = 0;
            for (; x; x = x->parent_) ++d;
            return d;
        };
        const Widget* a = old;
        const Widget* b = w;
        std::size_t da = depth(a), db = depth(b);
        for (; da > db; --da) a = a->parent_;
        for (; db > da; --db) b = b->parent_;
        while (a != b) {
            a = a->parent_;
            b = b->parent_;
        }
        const Widget* const common = a;
        // A subtree being destroyed without teardown (the silent path) may be partly destroyed:
        // the old chain is skipped up to and including `dying`.
        bool skip = dying && within(old, *dying);
        for (Widget* x = old; x != common; x = x->parent_) {
            if (skip) {
                skip = x != dying;
                continue;
            }
            x->hoverWithinNotify(false);
        }
        for (Widget* x = w; x != common; x = x->parent_) x->hoverWithinNotify(true);
    }
    // A live mouse or pen capture owns the cursor: its hover changes do not set it.
    if (k.type != PointerType::Touch && ctx_->platform_ && !cursorCapturer()) {
        ctx_->cursorWindow_ = this;
        try {
            ctx_->platform_->setCursor(w ? w->effectiveCursor() : PlatformBackend::Cursor::Arrow);
        } catch (...) {
            // Cosmetic, and reached from the destruction path: never propagates.
        }
    }
}

// One mouse per Context: a live capture in any of its windows owns the cursor (this window's
// first), so a pointer the platform reports over another window does not take it.
Widget* Window::cursorCapturer() const {
    auto own = [](const Window& w) -> Widget* {
        for (auto it = w.captures_.rbegin(); it != w.captures_.rend(); ++it)
            if (it->widget && it->pointer.type != PointerType::Touch) return it->widget;
        return nullptr;
    };
    if (Widget* c = own(*this)) return c;
    for (const Window* w : ctx_->windowPtrs_)
        if (w != this && !w->tearingDown_)
            if (Widget* c = own(*w)) return c;
    return nullptr;
}

void Window::applyCursor() {
    if (!ctx_->platform_ || tearingDown_ || ctx_->dragShowsCursor()) return;
    Widget* owner = cursorCapturer();
    // A finger's hover is not the mouse's: Arrow then.
    if (!owner && !(hoverOwner_ && hoverOwner_->type == PointerType::Touch)) owner = hover_;
    ctx_->cursorWindow_ = this;
    try {
        ctx_->platform_->setCursor(owner ? owner->effectiveCursor() : PlatformBackend::Cursor::Arrow);
    } catch (...) {
        // Cosmetic, and reached from the destruction path: never propagates.
    }
}

void Window::emitHoverSignals() {
    if (tearingDown_) return;
    emitOwedFocusChanged();
    emitHoverFeedback();
    if (hoverQueue_.empty()) return;
    // The two lists trade places, so both keep their capacity; what handlers owe meanwhile goes
    // to the fresh queue and waits for the next call.
    std::vector<std::pair<Widget*, bool>>& due = hoverDue_;
    due.clear();
    due.swap(hoverQueue_);
    std::size_t i = 0;
    try {
        // Removal is deferred under the caller's guard, so every widget listed stays alive.
        for (; i < due.size(); ++i) {
            Widget* const x = due[i].first;
            if (!x->dying_ && x->window_ == this && !ctx_->removalPending(*x)) x->hoverChanged.emit(due[i].second);
        }
    } catch (...) {
        hoverQueue_.insert(hoverQueue_.begin(), due.begin() + static_cast<std::ptrdiff_t>(i) + 1, due.end());
        due.clear();
        throw;
    }
    due.clear();
}

void Window::emitHoverFeedback() {
    if (hoverFeedback_.empty()) return;
    // Taken whole (the two lists trade places, so both keep their capacity): a handler's own
    // hover changes wait for the next call. Removal is deferred under the caller's guard, so
    // every widget listed stays alive.
    std::vector<Widget*>& due = hoverFeedbackDue_;
    due.clear();
    due.swap(hoverFeedback_);
    std::size_t i = 0;
    try {
        for (; i < due.size(); ++i) {
            Widget* const x = due[i];
            if (!x->dying_ && x->window_ == this && !ctx_->removalPending(*x) && x->enabled())
                ctx_->emitFeedback(UiFeedback::Hover, x);
        }
    } catch (...) {
        hoverFeedback_.insert(hoverFeedback_.begin(), due.begin() + static_cast<std::ptrdiff_t>(i) + 1, due.end());
        due.clear();
        throw;
    }
    due.clear();
}

void Window::pointerLeft(PointerKey k) {
    if (hoverOwner_ == k) setHover(nullptr, k);
    else if (!hover_ && tooltipTarget_ && tooltipKey_ == k) setTooltipTarget(nullptr, k);
}

bool Window::mayHover(PointerKey k) const {
    if (!hoverOwner_ || *hoverOwner_ == k) return true;
    return std::none_of(captures_.begin(), captures_.end(), [&](const PointerCapture& c) {
        return c.pointer == *hoverOwner_ && c.widget;
    });
}

void Window::refreshHover() {
    if (!hoverDirty_ || layoutDirty_) return;  // with layout pending, refresh after it runs
    if (!inputBlocks_.empty()) return;         // release() asks again
    hoverDirty_ = false;
    if (!hoverPos_) return;
    const PointerKey key = hoverPos_->key;
    if (hoverOwner_ && hoverOwner_->type == PointerType::Touch) return;
    // Any entry, live or dropped: a dropped capture ignores the pointer until its next Down,
    // and so does the refresh.
    if (findCapture(key) != captures_.end()) return;
    if (ctx_->findDead(*this, key) != ctx_->deadPresses_.end()) return;  // likewise a pen's dead press
    if (!mayHover(key)) return;
    // A sticky drag holds no capture entry but suppresses hover (drag_drop.hpp).
    if (ctx_->dragSticky() && key.type != PointerType::Touch) return;
    // The pointer rests: what is under it moved (a layout, a scroll, a popup or screen change).
    Widget* const under = hitTest(hoverPos_->pos, key.type);
    const Widget* const was = hover_;
    const bool sameTarget = under && tooltipTarget_ == under;
    hoverRefreshing_ = true;
    hoverHit(under, key);  // throws nothing
    hoverRefreshing_ = false;
    // Enabled or disabled under the pointer: its tooltip stays, but a tooltipAt may answer
    // something else now.
    const bool disabledUnder = std::exchange(tooltipTargetDisabled_, false);
    if (sameTarget && (disabledUnder || hover_ != was)) hoverMovedForTooltip(under, key, hoverPos_->pos);
}

bool Window::transferCapture(Widget& to, const PointerEvent& e) {
    auto cap = findCapture({e.type, e.pointerId});
    if (cap == captures_.end() || !cap->widget || !within(cap->widget, to)) return false;
    return moveCapture(to, e);
}

bool Window::moveCapture(Widget& to, const PointerEvent& e) {
    const PointerKey key{e.type, e.pointerId};
    auto cap = findCapture(key);
    if (cap == captures_.end() || !cap->widget) return false;
    Context::DispatchGuard guard(*ctx_);  // the Cancel handler is user code
    // Any capture move claims the pointer: its touch hold goes (D2).
    if (key.type == PointerType::Touch) disarmTouchHold(key.id);
    Widget* old = std::exchange(cap->widget, &to);
    cap->primary = false;  // the gesture is no longer a click
    if (old != &to) refreshPressed(*old);
    refreshPressed(to);
    // What lies between hears no more of the press (the Cancel goes to the old capturer alone).
    if (old != &to) detail::GestureArena::forgetPresses(*old, key.type, key.id, &to);
    if (mayHover(key)) setHover(to.visibleAt(e.pos) ? &to : nullptr, key);
    if (old != &to) applyCursor();  // the new capturer owns the cursor
    if (old != &to) {
        PointerEvent cancel = e;
        cancel.action = PointerAction::Cancel;
        detail::handleInFrame(*old, cancel);  // the old capturer only: no bubbling
    }
    // Any capture of a tracked pointer claims it, also the capturer's own re-capture (a pan on a
    // ScrollArea that was itself the hit target): its recognisers fail. At a widget's own Down
    // nothing is tracked yet (recognisers join after the Down's dispatch).
    if (gestureArena_ && !gestureMuted_) gestureArena_->claimed(key.id, key.type);
    return true;
}

void Window::handPressToMenu(const PointerEvent& e, const Popup* top, std::uint64_t generation) {
    // The topmost open Menu, when it opened (or opened again) during the Down.
    Menu* opened = nullptr;
    for (auto it = popups_.rbegin(); it != popups_.rend() && !opened; ++it) {
        if (!(*it)->isOpen()) continue;
        auto* m = dynamic_cast<Menu*>(*it);
        if (!m) return;  // another popup is above every menu
        opened = m;
    }
    if (!opened || (opened == top && opened->openGeneration_ == generation)) return;
    Menu* root = opened;
    for (Popup* o = opened->owner(); o; o = o->owner())
        if (auto* m = dynamic_cast<Menu*>(o); m && m->isOpen()) root = m;
    auto cap = findCapture({e.type, e.pointerId});
    if (cap == captures_.end() || !cap->widget || ctx_->removalPending(*root)) return;
    // A press already inside the chain (on one of its items) keeps its own capture.
    for (const Widget* x = cap->widget; x; x = x->parent_)
        if (auto* p = dynamic_cast<const Popup*>(x)) {
            for (const Popup* o = p; o; o = o->owner_)
                if (o == root) return;
            break;
        }
    if (moveCapture(*root, e)) root->pressTaken(e);
}

bool Window::capturedBy(const Widget& w, const PointerEvent& e) const {
    const PointerKey key{e.type, e.pointerId};
    return std::any_of(captures_.begin(), captures_.end(),
                       [&](const PointerCapture& c) { return c.pointer == key && c.widget == &w; });
}

void Window::refreshPressed(Widget& w) {
    bool pressed = std::any_of(captures_.begin(), captures_.end(),
                               [&](const PointerCapture& c) { return c.widget == &w; });
    w.setStateFlag(WidgetState::Pressed, pressed);
}

void Window::dropCapture(Widget& w, PointerKey k) {
    for (auto& c : captures_) {
        if (!(c.pointer == k) || c.widget != &w) continue;
        c.widget = nullptr;  // ignored until the pointer's next Down
        refreshPressed(w);
        detail::GestureArena::forgetPresses(w, k.type, k.id);
        if (k.type != PointerType::Touch) {
            rehoverOnRelease_ = k;  // its release re-hovers
            applyCursor();
        }
        return;
    }
}

void Window::dropCapturesIn(Widget& w, bool silent) {
    // Non-silent only. The spare's buffer, given back at the end, so a steady state allocates
    // nothing (a nested call finds no spare and allocates).
    std::vector<std::pair<Widget*, PointerKey>> dropped = std::move(droppedSpare_);
    dropped.clear();
    bool droppedCursor = false;
    for (auto& c : captures_) {
        if (!within(c.widget, w)) continue;
        Widget* lost = std::exchange(c.widget, nullptr);  // drop: ignored until the next Down
        refreshPressed(*lost);
        if (c.pointer.type != PointerType::Touch) {
            droppedCursor = true;
            // The rest of the gesture is ignored; its release re-hovers, so the hover and the
            // cursor catch up with where it ended.
            if (!silent) rehoverOnRelease_ = c.pointer;
        }
        if (!silent) dropped.emplace_back(lost, c.pointer);
    }
    // No user code: captureDropped may only record state (the silent path skips it, since the
    // widget may be partly destroyed).
    for (auto& [lost, key] : dropped) {
        lost->captureDropped(key.type, key.id);
        detail::GestureArena::forgetPresses(*lost, key.type, key.id);
    }
    droppedSpare_ = std::move(dropped);
    // A dropped mouse or pen capture hands the cursor back to the hover (or another capturer).
    if (droppedCursor) applyCursor();
}

void Window::pressesLeave(const Widget& w, Widget& from, const Widget* stop) {
    for (const PointerCapture& c : captures_)
        if (within(c.widget, w)) detail::GestureArena::forgetPresses(from, c.pointer.type, c.pointer.id, stop);
}

void Window::onSubtreeUnavailable(Widget& w, bool silent) {
    // Taken before anything that may run user code, so a nested call never sees it.
    const bool byDisable = std::exchange(unavailableByDisable_, false) && !silent;
    scopesDirty_ = true;  // a player scope inside may be going (never left dangling in the cache)
    // Its recognisers stop silently (no user code), and so do the touch holds inside it.
    if (gestureArena_) gestureArena_->dropIn(w, silent);
    disarmTouchHoldsIn(w);
    forgetAvoidanceIn(w);  // keyboard avoidance's saved ScrollAreas and target
    // The tooltip pointer is forgotten when the tooltip is destroyed (a hidden one is reused),
    // and so is its content widget's; a tooltip hidden from outside (the overlay) forgets its
    // programmatic anchor and retires its content. A tooltip source going away hides the hover
    // tooltip and cancels its timer; a programmatic anchor going away hides that tooltip.
    if (silent && within(tooltip_, w)) {
        tooltip_ = nullptr;
        tooltipContent_ = nullptr;
        tooltipRetired_ = nullptr;
        tooltipProgAnchor_ = nullptr;
        tooltipProgText_.reset();
        tooltipFocusAnchor_ = nullptr;
    }
    if (silent && within(tooltipContent_, w)) tooltipContent_ = nullptr;
    if (silent && within(tooltipRetired_, w)) tooltipRetired_ = nullptr;
    // Under a mouse or pen, disabling takes neither away: the widget stays under the pointer.
    const bool tooltipStays = byDisable && tooltipKey_.type != PointerType::Touch;
    if (within(tooltipSource_, w) && !tooltipStays) hideHoverTooltip();
    // A focus tooltip's widget going (removed, hidden, disabled, moved) hides it.
    if (within(focusTipSource_, w) || within(tooltipFocusAnchor_, w)) hideFocusTooltip();
    // Only removal, hiding or a window change take a programmatic tooltip away, not disabling.
    if (within(tooltipProgAnchor_, w) && !byDisable) dropProgrammaticTooltip();
    if (tooltip_ && within(tooltip_, w) && (tooltipProgAnchor_ || tooltipFocusAnchor_ || tooltipContent_))
        hideTooltipPopup();
    if (within(hover_, w)) changeHover(nullptr, {}, silent ? &w : nullptr);  // clears the owner too
    if (within(tooltipTarget_, w)) {
        if (tooltipStays) tooltipTargetDisabled_ = true;
        else setTooltipTarget(nullptr, {});
    }
    // Toasts that stop showing pause their timers (after the hover above, which resumes them).
    if (!silent && !tearingDown_) detail::toastsUnavailable(*this, w);
    dropCapturesIn(w, silent);
    if (!byDisable) dropTouchScrollsIn(w, silent);
    // A popup leaves the stack when it is hidden or destroyed, not when it is disabled, so a
    // disabled open popup can still be dismissed.
    auto gone = [&](const Widget* p) {
        if (!within(p, w)) return false;
        if (silent) return true;
        for (const Widget* x = p; x; x = x->parent_)
            if (!x->visible_ || x->dying_) return true;
        return false;
    };
    // A purged popup is closed (isOpen() means "on the stack") and hidden, so showing an
    // ancestor again does not bring it back. No user code runs: `closed` is not emitted. The
    // silent (destructor) path writes nothing, since the popup may be partly destroyed.
    // Non-silent only; the spare's buffer, as in dropCapturesIn.
    std::vector<Popup*> purged = std::move(purgedSpare_);
    purged.clear();
    std::erase_if(popups_, [&](Popup* p) {
        if (!gone(p)) return false;
        if (!silent) {
            purged.push_back(p);
            p->open_ = false;
            if (p->visible_) {
                p->visible_ = false;
                p->invalidateLayout();
            }
        }
        return true;
    });
    for (Popup* p : purged) p->openChanged();  // no user code
    // A hidden or destroyed modal leaves the modal stack (no user code here; focus is handled
    // below). A Dialog that lost it this way is told at the end.
    std::vector<Dialog*> lost;  // non-silent only
    std::erase_if(modals_, [&](Widget* m) {
        if (!gone(m)) return false;
        if (!silent && !tearingDown_)
            if (auto* d = dynamic_cast<Dialog*>(m)) lost.push_back(d);
        hoverDirty_ = true;
        return true;
    });
    std::erase_if(autoClose_, [&](const AutoClose& e) { return gone(e.popup); });
    // Hiding an owner closes every open popup it owns, in turn, wherever it is anchored: after
    // the next layout, as an auto-close (no user code runs here).
    if (!purged.empty()) {
        for (Popup* p : popups_)
            for (const Popup* o = p->owner_; o; o = o->owner_)
                if (std::find(purged.begin(), purged.end(), o) != purged.end()) {
                    markAutoClose(*p, true);
                    break;
                }
    }
    purgedSpare_ = std::move(purged);
    // A destroyed widget's afterLayout() request goes with it. A hidden or disabled one keeps it.
    if (silent) {
        std::erase_if(afterLayout_, [&](const Widget* x) { return within(x, w); });
        std::erase_if(resizedQueue_, [&](const Widget* x) { return within(x, w); });
        std::erase_if(hoverQueue_, [&](const std::pair<Widget*, bool>& h) { return within(h.first, w); });
        std::erase_if(hoverFeedback_, [&](const Widget* x) { return within(x, w); });
    }
    // A player's focus inside goes first (no user code), so the window focus's state clears.
    dropPlayerFocusIn(w);
    if (within(focused_, w)) {
        if (!silent) {
            setFocus(nullptr);
        } else {  // the widget is being destroyed: no user code may run
            focusWithinMoved(focused_, nullptr, &w);
            focused_->setStateFlag(WidgetState::Focused, false);
            focused_ = nullptr;
            focusAnnounced_ = false;
            focusChangedOwed_ = true;  // reported by emitHoverSignals or the next setFocus
            ctx_->requestRedraw();
            syncTextInput(true);
        }
    }
    // Last: an open Dialog that was hidden or is being removed emits finished(Rejected) and
    // returns focus (user code). The guard keeps every dialog alive until all have run.
    if (!lost.empty()) {
        Context::DispatchGuard guard(*ctx_);
        for (Dialog* d : lost) {
            try {
                d->modalLost();
            } catch (...) {
                ctx_->deferError(std::current_exception());  // rethrown by the next update()
            }
        }
    }
}

bool Window::openContextMenu(Widget& target, std::optional<Vec2> point, bool fromKeyboard) {
    if (target.window_ != this || ctx_->removalPending(target)) return false;
    for (Widget* w = &target; w; w = w->parent_) {
        if (!modals_.empty() && !inModalRegion(*w)) break;  // nothing outside the modal region
        // The point in w's own frame (a widget the pointer reached is never under a singular one).
        std::optional<Vec2> local = point;
        if (point) local = w->mapFromWindow(*point);
        if (point && !local) continue;
        const std::optional<Menu*> pick = w->contextMenuFor(target, local);
        if (!pick) continue;
        Menu* m = *pick;
        if (!m) return false;  // this widget opens nothing here
        if (!showsContextMenu(target, *m)) continue;
        return showContextMenu(target, *m, point, fromKeyboard);
    }
    return false;
}

bool Window::showsContextMenu(const Widget& target, const Menu& m) const {
    // Only a menu of this window's overlay that Popup::open accepts with target as anchor
    // (target is not inside it, nor inside a popup anchored in it).
    return m.window_ == this && m.parent_ == overlayPtr_ && !ctx_->removalPending(m) &&
           !themeChainReaches(target, m);
}

bool Window::showContextMenu(Widget& target, Menu& m, std::optional<Vec2> point, bool fromKeyboard) {
    // One menu at a time: every open Menu chain of this window closes first (focus returns
    // from it, so the new menu records the right return target), except one holding target.
    std::vector<Popup*> roots;
    for (Popup* p : popups_) {
        if (!p->isOpen() || !dynamic_cast<Menu*>(p)) continue;
        Popup* root = p;
        for (Popup* o = p->owner(); o; o = o->owner())
            if (o->isOpen() && dynamic_cast<Menu*>(o)) root = o;
        bool holdsTarget = false;
        for (const Widget* x = &target; x && !holdsTarget; x = x->parent_)
            if (auto* xp = dynamic_cast<const Popup*>(x))
                for (const Popup* o = xp; o && !holdsTarget; o = o->owner()) holdsTarget = o == root;
        if (!holdsTarget && std::find(roots.begin(), roots.end(), root) == roots.end()) roots.push_back(root);
    }
    if (!roots.empty()) {
        Context::DispatchGuard guard(*ctx_);  // closed handlers: removals wait
        for (Popup* r : roots) r->close();
        // A handler removed the target or the menu, or moved one of them away.
        if (target.window_ != this || m.window_ != this || ctx_->removalPending(target) ||
            ctx_->removalPending(m))
            return true;
    }
    if (point) m.showAt(target, *point, fromKeyboard);
    else m.showBelow(target, fromKeyboard);
    return true;
}

// ---- scrolling from a disabled widget ------------------------------------------------------------

namespace {

// f(area) for each enabled ScrollArea around w, innermost first, until f returns true. A TextEdit's
// find bar lies over the text and keeps its presses from it, so no finger inside it, on a disabled part
// or not, scrolls the editor. It lets the wheel through, from every part.
enum class Scrolling { Finger, Wheel };
template <class F>
void forAreasAround(const Widget& w, Scrolling by, F&& f) {
    const Window* const win = w.window();
    for (Widget* x = w.parent(); x && x->window() == win; x = x->parent()) {
        auto* area = dynamic_cast<ScrollArea*>(x);
        if (!area) continue;
        if (by == Scrolling::Finger && detail::ScrollMotionHook::keepsFingerFrom(*area, w)) return;
        if (area->enabled() && f(*area)) return;
    }
}

}  // namespace

void Window::armTouchScroll(const PointerEvent& e, Widget& target) {
    bool any = false;
    forAreasAround(target, Scrolling::Finger, [&](ScrollArea& area) {
        detail::ScrollMotionHook::trackTouch(area, e);
        any = true;
        return false;
    });
    if (any) touchScrolls_.push_back({{e.type, e.pointerId}, &target, e.button});
}

bool Window::startTouchScroll(const PointerEvent& e) {
    const PointerKey key{e.type, e.pointerId};
    const auto it = std::find_if(touchScrolls_.begin(), touchScrolls_.end(),
                                 [&](const TouchScroll& t) { return t.pointer == key; });
    if (it == touchScrolls_.end()) return false;
    ScrollArea* area = nullptr;
    forAreasAround(*it->target, Scrolling::Finger, [&](ScrollArea& a) {
        if (!detail::ScrollMotionHook::panWouldStart(a, e)) return false;
        area = &a;
        return true;
    });
    if (!area) return false;
    // From here the finger is the area's, as after any pan's start: no click, and an area that is
    // hidden, disabled or left outside a modal loses it.
    captures_.push_back({key, area, buttonBit(it->button), false});
    touchScrolls_.erase(it);
    detail::handleInFrame(*area, e);  // not past it: nothing else around the widget hears the Move
    // A subclass kept the Move for itself: nothing scrolls, and the rest of the finger is ignored.
    if (!detail::ScrollMotionHook::panningWith(*area, e.type, e.pointerId)) dropCapture(*area, key);
    return true;
}

void Window::endTouchScroll(PointerKey k) {
    const auto it = std::find_if(touchScrolls_.begin(), touchScrolls_.end(),
                                 [&](const TouchScroll& t) { return t.pointer == k; });
    if (it == touchScrolls_.end()) return;
    Widget* const target = it->target;
    touchScrolls_.erase(it);
    detail::GestureArena::forgetInScrollAreas(*target, k.type, k.id);
}

void Window::dropTouchScrollsIn(const Widget& w, bool silent) {
    std::erase_if(touchScrolls_, [&](const TouchScroll& t) {
        if (!within(t.target, w)) return false;
        if (!silent) detail::GestureArena::forgetInScrollAreas(*t.target, t.pointer.type, t.pointer.id);
        return true;
    });
}

void Window::dropTouchScrollsOutsideModal() {
    std::erase_if(touchScrolls_, [&](const TouchScroll& t) {
        if (inModalRegion(*t.target, true)) return false;
        detail::GestureArena::forgetInScrollAreas(*t.target, t.pointer.type, t.pointer.id);
        return true;
    });
}

void Window::dropTouchScrolls() {
    for (const TouchScroll& t : touchScrolls_)
        detail::GestureArena::forgetInScrollAreas(*t.target, t.pointer.type, t.pointer.id);
    touchScrolls_.clear();
}

std::vector<Context::DeadPress>::iterator Context::findDead(const Window& w, Window::PointerKey k) {
    // A WorldScreen's pointers are its own; the windows share theirs.
    const Window* const world = w.worldSurface_ ? &w : nullptr;
    return std::find_if(deadPresses_.begin(), deadPresses_.end(),
                        [&](const DeadPress& d) { return d.key == k && d.world == world; });
}

void Context::pressDead(const Window& w, const PointerEvent& e) {
    // Ids whose Up never came (their window was gone): the oldest goes.
    if (deadPresses_.size() >= 16) deadPresses_.erase(deadPresses_.begin());
    deadPresses_.push_back({w.worldSurface_ ? &w : nullptr, {e.type, e.pointerId}, buttonBit(e.button)});
}

bool Context::deadPress(const Window& w, const PointerEvent& e) {
    if (deadPresses_.empty() || e.action == PointerAction::Leave) return false;
    const auto it = findDead(w, {e.type, e.pointerId});
    if (it == deadPresses_.end()) return false;
    const std::uint32_t bit = buttonBit(e.button);
    if (e.action == PointerAction::Down) {
        if (it->buttons & bit) {
            deadPresses_.erase(it);
            return false;
        }
        it->buttons |= bit;
    } else if (e.action != PointerAction::Move) {
        it->buttons = e.action == PointerAction::Cancel ? 0 : it->buttons & ~bit;
        if (!it->buttons) deadPresses_.erase(it);
    }
    return true;
}

void Window::scrollAround(const Widget& disabled, const ScrollEvent& e) {
    forAreasAround(disabled, Scrolling::Wheel, [&](ScrollArea& area) { return detail::handleInFrame(area, e); });
}

// ---- the touch hold (Layer 4b D2) ---------------------------------------------------------------

void detail::HoldHook::continuousDrag(Widget& w) {
    if (Window* win = w.window()) win->continuousDown_ = &w;
}

bool detail::HoldHook::touchHoldAsks(const Widget& w) {
    const Window* win = w.window();
    return win && win->touchHoldWalk_;
}

void Window::disarmTouchHold(std::uint64_t id) {
    for (auto it = touchHolds_.begin(); it != touchHolds_.end(); ++it) {
        if (it->id != id) continue;
        ctx_->cancelTimer(it->timer);
        touchHolds_.erase(it);
        return;
    }
}

void Window::disarmTouchHolds() {
    for (const TouchHold& h : touchHolds_) ctx_->cancelTimer(h.timer);
    touchHolds_.clear();
}

void Window::disarmTouchHoldsIn(const Widget& w) {
    std::erase_if(touchHolds_, [&](const TouchHold& h) {
        if (!within(h.target, w) && !within(h.handler, w)) return false;
        ctx_->cancelTimer(h.timer);
        return true;
    });
}

void Window::disarmTouchHoldsOutsideModal() {
    if (modals_.empty()) return;
    std::erase_if(touchHolds_, [&](const TouchHold& h) {
        if (inModalRegion(*h.target, true) && (!h.handler || inModalRegion(*h.handler, true))) return false;
        ctx_->cancelTimer(h.timer);
        return true;
    });
}

Widget* Window::touchHoldOwner(Widget& target, Vec2 point, bool handlers, Menu*& menu, bool* secondary) {
    menu = nullptr;
    if (secondary) *secondary = false;
    if (target.window_ != this || ctx_->removalPending(target)) return nullptr;
    struct WalkScope {  // contextMenuFor runs no user code: nothing re-enters this walk
        bool& flag;
        bool before;
        explicit WalkScope(bool& f) : flag(f), before(std::exchange(f, true)) {}
        ~WalkScope() { flag = before; }
    } scope(touchHoldWalk_);
    for (Widget* w = &target; w; w = w->parent_) {
        if (!modals_.empty() && !inModalRegion(*w)) break;  // as openContextMenu
        const std::optional<Vec2> local = w->mapFromWindow(point);
        if (!local) continue;
        if (handlers && w->acceptsTouchHold(*local)) return w;
        if (const std::optional<Menu*> pick = w->contextMenuFor(target, local)) {
            Menu* m = *pick;
            if (!m) return nullptr;  // this widget opens nothing here
            if (showsContextMenu(target, *m)) {
                menu = m;
                return w;
            }
            // A menu that would not open (as openContextMenu) counts as none.
        }
        // A long press as a secondary click (Widget::secondaryClicked), while one is wanted.
        if (handlers && secondary && w->takesActivation() && w->secondaryClicked.size() > 0) {
            *secondary = true;
            return w;
        }
    }
    return nullptr;
}

void Window::armTouchHold(const PointerEvent& e, Widget& target) {
    if (e.type != PointerType::Touch || e.button != 0 || tearingDown_) return;
    const auto cap = findCapture({e.type, e.pointerId});
    // The Down's handlers (a menu bar title opening its menu, handPressToMenu) may have given
    // the finger to something off the target's chain: then it is not the target's to hold.
    if (cap == captures_.end() || !cap->widget || !within(&target, *cap->widget)) return;
    // A second finger cancels a one-finger gesture: none arms while another finger is held.
    for (const PointerCapture& c : captures_)
        if (c.pointer.type == PointerType::Touch && c.pointer.id != e.pointerId && c.widget) return;
    // A continuous drag control on the path took this Down (a Slider, a Splitter handle, a scrub
    // press): held still and then dragged, it keeps dragging, so no hold arms (ruling F-I1).
    for (const Widget* w = &target; w && continuousDown_; w = w->parent_)
        if (w == continuousDown_) return;
    Menu* menu = nullptr;
    bool secondary = false;
    Widget* const owner = touchHoldOwner(target, e.pos, true, menu, &secondary);
    if (!owner) return;  // nothing on the path wants a hold: no timer
    const std::uint64_t id = e.pointerId;
    touchHolds_.push_back({id, &target, menu ? nullptr : owner, e.pos, e});
    touchHolds_.back().secondary = secondary;
    touchHolds_.back().timer =
        ctx_->addTimer(ctx_->gestureSettings().longPressSeconds, [this, id] { touchHoldDeadline(id); });
}

void Window::claimHeldTouch(Widget& target, std::uint64_t id) {
    if (gestureArena_ && !gestureMuted_) gestureArena_->claimed(id, PointerType::Touch);  // user code
    detail::GestureArena::forgetInScrollAreas(target, PointerType::Touch, id);
}

void Window::touchHoldDeadline(std::uint64_t id) {
    const auto it = std::find_if(touchHolds_.begin(), touchHolds_.end(), [&](const TouchHold& h) { return h.id == id; });
    if (it == touchHolds_.end()) return;
    it->timer = TimerId::Invalid;  // fired
    TouchHold h = *it;
    h.last.mods = ctx_->heldModifiers();  // now, not at the finger's last event
    const PointerKey key{PointerType::Touch, id};
    const auto cap = findCapture(key);
    const bool live = cap != captures_.end() && cap->widget && h.target->window_ == this &&
                      !ctx_->removalPending(*h.target);
    // The app's long press wins (it fires first at the same deadline, and is still tracking
    // when its own delay is longer).
    if (!live || (gestureArena_ && gestureArena_->longPressTracks(PointerType::Touch, id))) {
        disarmTouchHold(id);
        return;
    }
    Context::DispatchGuard guard(*ctx_);
    if (h.secondary) {
        disarmTouchHold(id);
        Menu* none = nullptr;
        bool still = false;
        if (ctx_->removalPending(*h.handler) || touchHoldOwner(*h.target, h.last.pos, true, none, &still) != h.handler ||
            !still)
            return;
        // A drag press of the finger wins (a hold then a move drags): no secondary click.
        if (detail::GestureArena::dragPressPending(*this, PointerType::Touch, id)) return;
        claimHeldTouch(*h.target, id);
        // The finger clicks nothing more: its capturer gets one Cancel, and the rest of it is
        // ignored until its Up (as for a menu hold).
        cancelForGesture(key, h.last.pos);
        if (findCapture(key) == captures_.end()) captures_.push_back({key, nullptr, buttonBit(0), false});
        if (h.handler->window_ != this || ctx_->removalPending(*h.handler)) return;
        ctx_->haptic(HapticFeedback::Medium);
        h.handler->emitPointerActivation(h.handler->secondaryClicked, h.last.pos);
        return;
    }
    if (h.handler) {
        disarmTouchHold(id);
        Menu* none = nullptr;
        // `none` set: the handler answered with its context menu, not acceptsTouchHold.
        if (ctx_->removalPending(*h.handler) || touchHoldOwner(*h.target, h.last.pos, true, none) != h.handler ||
            none)
            return;
        // Every pending drag press of the finger goes, as a winning long press's does (rule 7):
        // the Context's, and the built-in touch long-press drags on the path.
        ctx_->dragPressEnded(*this, h.last);
        detail::GestureArena::dropDragPresses(*h.target, PointerType::Touch, id);
        claimHeldTouch(*h.target, id);
        if (!moveCapture(*h.handler, h.last)) return;
        // The old capturer's Cancel and the claim's handlers are user code.
        if (h.handler->window_ != this || ctx_->removalPending(*h.handler) || !capturedBy(*h.handler, h.last)) return;
        ctx_->haptic(HapticFeedback::Medium);
        PointerEvent ev = h.last;
        const std::optional<Vec2> local = h.handler->mapFromWindow(ev.pos);
        if (!local) return;
        ev.pos = *local;
        h.handler->touchHeld(ev);
        return;
    }
    // A drag press of the finger may still start: the menu waits for the Up (a long press then
    // drag drags; a long press then lift opens the menu).
    if (detail::GestureArena::dragPressPending(*this, PointerType::Touch, id)) {
        it->atUp = true;
        return;
    }
    disarmTouchHold(id);
    openHeldMenu(*h.target, h.last, false);
}

bool Window::openHeldMenu(Widget& target, const PointerEvent& e, bool released) {
    Menu* menu = nullptr;
    Widget* const owner = touchHoldOwner(target, e.pos, false, menu);
    if (!owner) return false;  // none would open now: the finger goes on as usual
    Context::DispatchGuard guard(*ctx_);  // removals wait for the whole step
    const PointerKey key{PointerType::Touch, e.pointerId};
    claimHeldTouch(target, e.pointerId);
    // The capturer and its ancestors get one Cancel; the rest of the finger is ignored until its
    // Up (lifting activates no item of the menu).
    cancelForGesture(key, e.pos);
    if (!released && findCapture(key) == captures_.end()) captures_.push_back({key, nullptr, buttonBit(0), false});
    ctx_->haptic(HapticFeedback::Medium);
    for (Widget* w = &target; w; w = w->parent_) {
        if (w->window_ != this) break;
        if (!ctx_->removalPending(*w))
            if (const std::optional<Vec2> local = w->mapFromWindow(e.pos)) w->touchContextPress(*local);
        if (w == owner) break;
    }
    // The handlers are user code: the walk runs again (still as the hold's, so a widget that
    // passes on a touch hold, a TextEdit that cannot take focus, passes again). It stops at a
    // modal one of them opened, and answers from their new state. Only the same owner's menu
    // opens; a handler that removed or moved the target, or changed the owner, opens nothing.
    Menu* now = nullptr;
    if (touchHoldOwner(target, e.pos, false, now) != owner || !now) return true;
    showContextMenu(target, *now, e.pos, false);
    return true;
}

int Window::countClick(const PointerEvent& e) {
    // Touch ids are per finger (each tap is a new id), so all touch Downs share one record; a
    // touch Down continues it only once its finger is released and no other finger is down.
    const PointerKey key{e.type, e.type == PointerType::Touch ? 0 : e.pointerId};
    const double now = ctx_->time();
    const double interval = ctx_->doubleClickInterval();
    // Forget Downs too old to continue (touch ids are per finger, so this keeps the list short).
    // A Down exactly one interval old is forgotten too, so an interval of 0 turns counting off
    // even for Downs queued in one update (they share a time()).
    std::erase_if(lastDowns_, [&](const LastDown& d) { return now - d.time >= interval; });
    auto it = std::find_if(lastDowns_.begin(), lastDowns_.end(),
                           [&](const LastDown& d) { return d.key == key; });
    int count = 1;
    if (e.clicks > 0) {
        count = ctx_->clicksWithoutTaken(e);
    } else if (it != lastDowns_.end() && it->button == e.button) {
        const float slop = e.type == PointerType::Touch ? kDoubleClickTouchSlop : kDoubleClickSlop;
        const Vec2 d = e.pos - it->pos;
        const bool touchBusy =
            e.type == PointerType::Touch &&
            (!it->released || std::any_of(captures_.begin(), captures_.end(), [](const PointerCapture& c) {
                return c.pointer.type == PointerType::Touch;
            }));
        if (!touchBusy && d.x * d.x + d.y * d.y <= slop * slop) count = it->count + 1;
    }
    const LastDown rec{key, now, e.pos, e.button, count};
    if (it != lastDowns_.end()) *it = rec;
    else lastDowns_.push_back(rec);
    return count;
}

int Context::clicksWithoutTaken(const PointerEvent& e) {
    if (e.type != PointerType::Mouse || e.button < 0 || e.button >= static_cast<int>(takenClicks_.size()))
        return e.clicks;
    int& taken = takenClicks_[static_cast<std::size_t>(e.button)];
    if (e.clicks <= taken) taken = 0;  // the platform counts from the start again
    return e.clicks - taken;
}

void Context::forgetClicks(const PointerEvent& e) {
    takenClicks_[static_cast<std::size_t>(e.button)] = e.clicks;
    for (Window* w : windowPtrs_)
        std::erase_if(w->lastDowns_, [](const Window::LastDown& d) { return d.key.type == PointerType::Mouse; });
}

void Context::endHeldMousePress(const PointerEvent& e) {
    const Window::PointerKey key{e.type, e.pointerId};
    for (std::size_t i = 0; i < windowPtrs_.size(); ++i) {
        Window& w = *windowPtrs_[i];
        const auto cap = w.findCapture(key);
        if (cap == w.captures_.end() || !(cap->buttons & buttonBit(e.button))) continue;
        // Where the pointer is in that window; nowhere when it is in another.
        const Vec2 pos = w.hoverPos_ && w.hoverPos_->key == key ? w.hoverPos_->pos : Vec2{-1e6f, -1e6f};
        w.routePointer(PointerEvent{PointerAction::Cancel, e.type, pos, e.button, e.pointerId, 0, e.mods});
    }
}

void Window::gestureDown(const PointerEvent& e, Widget& target, Widget* consumer) {
    // Without a recogniser on the path, one null read per widget and no arena.
    bool any = gestureArena_ && gestureArena_->tracking();
    for (const Widget* w = &target; w && !any; w = w->parent_) {
        any = w->gestures_ != nullptr && !w->gestures().empty();
        if (w == consumer) break;
    }
    if (!any) return;
    if (!gestureArena_) gestureArena_ = std::make_unique<detail::GestureArena>(*this);
    gestureArena_->pointerDown(e, target, consumer);
}

void Window::cancelForGesture(PointerKey k, Vec2 pos) {
    if (findCapture(k) == captures_.end()) return;
    struct Mute {
        bool& muted;
        bool was;
        explicit Mute(bool& m) : muted(m), was(std::exchange(m, true)) {}
        ~Mute() { muted = was; }
    } mute{gestureMuted_};
    routePointer(PointerEvent{PointerAction::Cancel, k.type, pos, 0, k.id, 0, ctx_->heldModifiers()});
}

void Window::routePointer(const PointerEvent& in) {
    PointerEvent e = in;
    if (e.action == PointerAction::Down) e.clicks = countClick(e);
    struct Routing {
        int& depth;
        explicit Routing(int& d) : depth(d) { ++depth; }
        ~Routing() { --depth; }
    } routing{pointerRouting_};
    const bool touch = e.type == PointerType::Touch;
    const PointerKey key{e.type, e.pointerId};
    if (touch && (e.action == PointerAction::Up || e.action == PointerAction::Cancel)) {
        for (LastDown& d : lastDowns_)
            if (d.key.type == PointerType::Touch) d.released = true;
    }
    auto cap = findCapture(key);
    // The rest of a press on a disabled widget. A recogniser's Cancel of the area that pans is not
    // the pointer's: the finger is still down.
    const bool dead = gestureMuted_ ? ctx_->findDead(*this, key) != ctx_->deadPresses_.end()
                                    : ctx_->deadPress(*this, e);
    // The mouse or pen position that hover refresh re-hit-tests after a layout change.
    if (!touch && (e.action == PointerAction::Down || e.action == PointerAction::Move ||
                   e.action == PointerAction::Up)) {
        hoverPos_ = HoverPos{key, e.pos};
        ctx_->pointerSeen_ = Context::PointerSeen{this, key.type, key.id};
    }
    // A Leave's own bookkeeping runs also when a drag takes the event (a sticky drag takes every
    // window's): the window the pointer left keeps no hover, so a later layout there does not
    // re-hover at a stale point (no hover, cursor or tooltip of a window the pointer is not in).
    if (!touch && e.action == PointerAction::Leave) {
        if (hoverPos_ && hoverPos_->key == key) hoverPos_.reset();
        pointerLeft(key);
        hoverTipHeldAt_.reset();  // coming back counts as a move
        dragRestAt_.reset();
    }
    // The release of a press a sticky drag consumed (drag_drop.hpp) is the session's too.
    if (ctx_->dragSwallows(e)) return;
    // A drag session owns its pointer until the drag ends (drag_drop.hpp).
    // A sticky one takes no pointer that is still pressed, on a disabled widget either.
    if (!(dead && ctx_->dragSticky()) && ctx_->dragOwns(*this, e)) {
        ctx_->dragPointer(*this, e);
        return;
    }
    // The touch hold (D2): any Down disarms every hold (another finger, a mouse); the finger's
    // Move past the slop, its Up or its Cancel disarms its own. An at-Up hold's Up opens the
    // menu instead of being delivered.
    if (!touchHolds_.empty() && e.action == PointerAction::Down) {
        disarmTouchHolds();
    } else if (!touchHolds_.empty() && touch && e.action != PointerAction::Leave) {
        const auto h = std::find_if(touchHolds_.begin(), touchHolds_.end(),
                                    [&](const TouchHold& x) { return x.id == e.pointerId; });
        if (h != touchHolds_.end()) {
            const Vec2 d = e.pos - h->down;
            // An at-Up menu hold waits for its drag press, which starts past kLongPressSlop: a
            // Move inside that keeps the menu (it neither disarms it nor starts the drag).
            float slop = ctx_->gestureSettings().touchSlop;
            if (h->atUp) slop = std::max(slop, kLongPressSlop);
            if (e.action == PointerAction::Move && !(d.x * d.x + d.y * d.y > slop * slop)) {
                h->last = e;
            } else if (e.action == PointerAction::Up && h->atUp && e.button == 0) {
                Widget* const target = h->target;
                disarmTouchHold(e.pointerId);
                if (cap != captures_.end() && cap->widget && openHeldMenu(*target, e, true)) return;
            } else {
                disarmTouchHold(e.pointerId);
            }
        }
    }
    // Gestures (gesture.hpp): a Down for a pointer still tracked cancels its stale sequence; a
    // Move, Up or Cancel of a tracked pointer is offered to its recognisers before dispatch.
    if (gestureArena_ && !gestureMuted_) {
        if (e.action == PointerAction::Down) {
            if (e.button == 0 && gestureArena_->tracks(e.type, e.pointerId)) {
                PointerEvent stale = e;
                stale.action = PointerAction::Cancel;
                gestureArena_->pointerEvent(stale);
            }
        } else if (e.action != PointerAction::Leave) {
            if (gestureArena_->pointerEvent(e) == detail::GestureArena::Fed::Taken) return;
        }
        cap = findCapture(key);  // recognisers' handlers may have changed the captures
    }
    // A capturer whose chain became singular (a scale of 0) can no longer be reached: it loses
    // the capture at its pointer's next event, which it never sees (captureDropped, as for a
    // hidden capturer). The rest of the gesture is ignored and its release re-hovers.
    if (e.action != PointerAction::Leave && cap != captures_.end() && cap->widget &&
        detail::chainTransformed(*cap->widget) && !cap->widget->mapFromWindow(e.pos)) {
        Widget* lost = std::exchange(cap->widget, nullptr);
        refreshPressed(*lost);
        if (within(tooltipSource_, *lost)) hideHoverTooltip();  // as for a hidden capturer
        if (!touch) {
            if (hoverOwner_ == key && hover_ && within(hover_, *lost)) setHover(nullptr, key);
            rehoverOnRelease_ = key;
            applyCursor();
        }
        lost->captureDropped(key.type, key.id);  // records state only (no user code)
        detail::GestureArena::forgetPresses(*lost, key.type, key.id);
    }

    switch (e.action) {
    case PointerAction::Down: {
        if (rehoverOnRelease_ == key) rehoverOnRelease_.reset();
        endTouchScroll(key);  // a stale one: its Up never came
        hoverTipHeldAt_.reset();
        hideHoverTooltip();
        setFocusVisible(false);  // pointer interaction hides the focus ring
        if (!ctx_->pressObservers_.empty()) {
            // An observer may not change the list (press_hook.hpp); the bound is only a guard.
            auto& list = ctx_->pressObservers_;
            const bool wanted =
                std::any_of(list.begin(), list.end(), [](const detail::PressObserver* o) { return o->wantsPresses(); });
            Widget* const under = wanted ? hitTest(e.pos, e.type) : nullptr;
            for (std::size_t i = 0; wanted && i < list.size(); ++i)
                if (list[i]->wantsPresses()) list[i]->pointerPressed(*this, e, under);
        }
        if (dead) return;  // another button of it
        const std::uint32_t bit = buttonBit(e.button);
        if (cap != captures_.end()) {
            if (!(cap->buttons & bit)) {
                // A chorded press on a captured pointer joins the capture; it never steals it.
                cap->buttons |= bit;
                cap->primary = cap->primary || e.button == 0;
                if (cap->widget) dispatch(cap->widget, e);
                return;
            }
            // A Down without the previous Up for this button: release, no click.
            Widget* old = cap->widget;
            captures_.erase(cap);
            if (old) {
                refreshPressed(*old);
                old->captureDropped(key.type, key.id);  // records state only (no user code)
                detail::GestureArena::forgetPresses(*old, key.type, key.id);
            }
            if (old && !touch) applyCursor();  // the capture ended
        }
        // Light dismiss: a press outside the topmost dismissible popup's chain closes the chain.
        if (const Dismiss d = popupDismissedAt(e.pos, e.type); d.root) {
            // A context click that dismisses a menu chain goes on, so it can open the next
            // context menu at once.
            const bool route = d.route || (e.button == 2 && !touch && dynamic_cast<Menu*>(d.root));
            if (!route) {
                // A dropped capture: the rest of this gesture (Moves, the Up) is ignored too.
                captures_.push_back({key, nullptr, bit, false});
                d.root->close();
                return;
            }
            d.root->close();  // then routed as usual (closed handlers may have changed the tree)
        }
        // Gestures (rule 3): a Down the pending recognisers cannot reach resolves them (a tap
        // waiting for its double tap fires) before this Down is dispatched.
        if (e.button == 0 && gestureArena_ && !gestureMuted_ && gestureArena_->pending())
            gestureArena_->beforeDown(e, ItemView::pressTarget(hitTest(e.pos, e.type)));
        Widget* const hit = hitTest(e.pos, e.type);
        Widget* target = ItemView::pressTarget(hit);  // a disabled row leaves it to its view
        if ((target || !touch) && mayHover(key)) hoverHit(hit, key);
        if (!target) {
            // On a disabled widget nothing is pressed and, but for the mouse, the rest of the press is
            // dead. Only a finger's drag still scrolls.
            if (hit && key.type != PointerType::Mouse) ctx_->pressDead(*this, e);
            if (touch && hit) armTouchScroll(e, *hit);
            return;
        }
        // A press in a floating dock frame raises it, also when a child consumes the Down (P24).
        detail::raiseDockFrameOf(*target);
        captures_.push_back({key, target, bit, e.button == 0});
        refreshPressed(*target);
        if (!touch) applyCursor();  // the capturer owns the cursor
        // A press on the modal itself (a Dialog's scrim or card) keeps a focus already inside it.
        const bool keepFocus = target == modal() && focused_ && themeChainReaches(*focused_, *target);
        // A finger on a disabled row may pan: the view takes the focus at the tap's end, as for any row.
        const bool later = touch && target != hit;
        if (target->isFocusable() && target->focusOnPress() && !keepFocus && !later) {
            const bool wasActive = textInputActive_;
            target->focus();
            // Focus handlers are user code: they may have hidden, disabled or removed the target.
            cap = findCapture(key);
            if (cap == captures_.end() || cap->widget != target || ctx_->removalPending(*target))
                return;
            // The user may have hidden the on-screen keyboard while text input stayed cached as
            // active (Android Back), so a tap on any text field asks the platform again.
            if (wasActive && focused_ == target && target->acceptsTextInput()) reassertTextInput();
        }
        // Press-drag-release: a menu this press opens takes its capture (handPressToMenu).
        const Popup* topBefore = nullptr;
        for (auto it = popups_.rbegin(); it != popups_.rend() && !topBefore; ++it)
            if ((*it)->isOpen()) topBefore = *it;
        const std::uint64_t generationBefore = topBefore ? topBefore->openGeneration_ : 0;
        continuousDown_ = nullptr;  // a continuous drag control marks the Down (HoldHook)
        Widget* const consumer = dispatchConsumer(target, e);
        if (e.button == 0 && !gestureMuted_) gestureDown(e, *target, consumer);
        // A press that may start a drag (a drag source's): judged at its Moves.
        if (e.button == 0) {
            cap = findCapture(key);
            if (cap != captures_.end() && cap->widget) ctx_->dragPressed(*this, *cap->widget, consumer, e);
        }
        // A context click: after the Down, the nearest context menu opens at the pointer (unless
        // a handler moved the target away or removed it).
        if (e.button == 2 && !touch && target->window_ == this && !ctx_->removalPending(*target))
            openContextMenu(*target, e.pos, false);
        handPressToMenu(e, topBefore, generationBefore);
        // A touch held still from here opens a context menu or goes to a widget that wants it.
        if (touch && e.button == 0 && target->window_ == this && !ctx_->removalPending(*target))
            armTouchHold(e, *target);
        continuousDown_ = nullptr;
        // A double click's second Down (Widget::doubleClicked): after the Down's handlers, on the
        // widget it hit while that widget still holds the press.
        if (e.button == 0 && e.clicks == 2) {
            cap = findCapture(key);
            if (cap != captures_.end() && cap->widget == target && target->window_ == this)
                target->emitPointerActivation(target->doubleClicked, e.pos);
        }
        return;
    }
    case PointerAction::Move: {
        if (cap != captures_.end()) {
            Widget* c = cap->widget;
            if (!c) return;
            // The press's drag starts here (the capturer gets Cancel instead of this Move).
            if (ctx_->dragPressMoved(*this, e)) return;
            // While captured, hover only applies to the capturer.
            if (mayHover(key)) setHover(c->visibleAt(e.pos) ? c : nullptr, key);
            dispatch(c, e);
            return;
        }
        if (startTouchScroll(e)) return;
        if (dead) {
            // Off the widget, its hover tooltip goes; nothing else is hovered until the pen lifts.
            if (!touch && hitTest(e.pos, e.type) != tooltipTarget_) pointerLeft(key);
            return;
        }
        Widget* const hit = hitTest(e.pos, e.type);
        Widget* target = enabledOrNull(hit);
        if (!touch && mayHover(key)) {
            // The first real move after a drag that the keyboard or a pad ended: as if it came from
            // elsewhere, so the tooltip starts.
            if (hoverTipHeldAt_ ? *hoverTipHeldAt_ != e.pos : focusTipFirst_ && dragRestAt_ != e.pos) {
                hoverTipHeldAt_.reset();
                focusTipFirst_ = false;
                setTooltipTarget(nullptr, key);
            }
            const bool sameTarget = hit && tooltipTarget_ == hit;
            // A hover tooltip this move starts ends a focus tooltip (setTooltipOnFocus).
            struct ByMove {
                bool& flag;
                explicit ByMove(bool& f) : flag(f) { flag = true; }
                ~ByMove() { flag = false; }
                ByMove(const ByMove&) = delete;
                ByMove& operator=(const ByMove&) = delete;
            } byMove(hoverByMove_);
            hoverHit(hit, key);
            // Over the same widget, a per-position tooltip (Widget::tooltipAt) may change.
            if (sameTarget) hoverMovedForTooltip(hit, key, e.pos);
            // The mouse came from another window that set the cursor (one mouse per Context),
            // over a hover that did not change: this window's cursor applies again.
            if (ctx_->cursorWindow_ != this && !cursorCapturer()) applyCursor();
        }
        if (target) dispatch(target, e);
        return;
    }
    case PointerAction::Up:
    case PointerAction::Cancel: {
        ctx_->dragPressEnded(*this, e);
        endTouchScroll(key);
        if (cap == captures_.end()) {
            if (e.action == PointerAction::Cancel) {
                // A pen's press on a disabled widget hovered nothing: what is under it may by now.
                if (dead && !touch) {
                    hoverDirty_ = true;
                    ctx_->requestRedraw();
                }
                return;
            }
            Widget* const hit = hitTest(e.pos, e.type);
            Widget* target = enabledOrNull(hit);
            const bool stillDead = dead && ctx_->findDead(*this, key) != ctx_->deadPresses_.end();
            if (!touch && !stillDead && mayHover(key)) hoverHit(hit, key);
            if (target && !dead) dispatch(target, e);
            return;
        }
        const std::uint32_t bit = buttonBit(e.button);
        if (e.action == PointerAction::Up) {
            if (!(cap->buttons & bit)) return;  // not a button of this capture: ignore
        }
        Widget* c = cap->widget;
        if (!c) {  // dropped: releases are ignored, and the drop ends with the last button
            cap->buttons = e.action == PointerAction::Cancel ? 0 : cap->buttons & ~bit;
            if (cap->buttons) return;
            captures_.erase(cap);
            // A drag cancelled while the button was held (Escape): the hover and the cursor
            // catch up with where the gesture ended.
            if (rehoverOnRelease_ == key) {
                rehoverOnRelease_.reset();
                if (touch) return;
                // This window hears the release, but another may lie over it there.
                const Context::DragSpot at = ctx_->dragLocate(*this, e.pos);
                ctx_->pointerNowIn(at.window, key.id, key.type, at.pos);
                if (at.window->mayHover(key)) at.window->hoverHit(at.window->hitTest(at.pos, e.type), key);
                if (at.window != this) at.window->applyCursor();
            }
            return;
        }
        dispatch(c, e);
        // Handlers cannot add or erase captures, but hiding or disabling may have dropped this
        // one, and capturePointer may have moved it to an ancestor.
        cap = findCapture(key);
        Widget* now = cap->widget;
        bool stillCaptured = now == c;
        if (stillCaptured && e.action == PointerAction::Up && e.button == 0)
            cap->primaryInside = c->visibleAt(e.pos);
        // A secondary click (Widget::secondaryClicked): the right button released inside the
        // widget that still holds its press.
        const bool secondary =
            stillCaptured && e.action == PointerAction::Up && e.button == 2 && c->visibleAt(e.pos);
        cap->buttons = e.action == PointerAction::Cancel ? 0 : cap->buttons & ~bit;
        if (cap->buttons) {  // other buttons are still held: the capture continues
            if (secondary) c->emitPointerActivation(c->secondaryClicked, e.pos);
            return;
        }
        const bool click = cap->primary && cap->primaryInside;
        captures_.erase(cap);
        if (rehoverOnRelease_ == key) rehoverOnRelease_.reset();  // dropped by a handler: re-hovers below
        if (now) {
            refreshPressed(*now);
            detail::GestureArena::forgetPresses(*now, key.type, key.id);
        }
        if (stillCaptured && e.action == PointerAction::Up && click && c->activateOnClick_ &&
            !ctx_->removalPending(*c))
            c->runActivate();
        if (secondary && c->window_ == this) c->emitPointerActivation(c->secondaryClicked, e.pos);
        if (touch) {
            pointerLeft(key);
        } else {
            if (mayHover(key)) hoverHit(hitTest(e.pos, e.type), key);
            applyCursor();  // the capture ended: the hover's (also when the hover did not change)
        }
        return;
    }
    case PointerAction::Leave:
        if (hoverPos_ && hoverPos_->key == key) hoverPos_.reset();
        pointerLeft(key);
        return;
    }
}

void detail::PressHook::add(Context& c, PressObserver& o) {
    if (std::find(c.pressObservers_.begin(), c.pressObservers_.end(), &o) == c.pressObservers_.end())
        c.pressObservers_.push_back(&o);
}

void detail::PressHook::remove(Context& c, PressObserver& o) { std::erase(c.pressObservers_, &o); }

}  // namespace wb
