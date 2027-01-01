// Input capture for remapping (Context::captureNextInput) and the pad button names.
#include "widgetbox/input_capture.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <utility>

#include "gamepad_state.hpp"
#include "key_names.hpp"
#include "widgetbox/context.hpp"

namespace wb {

using detail::setOwnFlag;

namespace {

// In GamepadButton order.
constexpr std::array<std::string_view, 19> kButtonNames = {
    "A", "B", "X", "Y", "DPadUp", "DPadDown", "DPadLeft", "DPadRight", "Start", "Back",
    "LeftShoulder", "RightShoulder", "LeftStick", "RightStick", "Guide", "Misc", "Touchpad",
    "LeftTrigger", "RightTrigger"};
static_assert(kButtonNames.size() == static_cast<std::size_t>(GamepadButton::RightTrigger) + 1);

constexpr float kTake = 0.5f;      // a stick or trigger is taken past this
constexpr float kRelease = 0.35f;  // and swallowed until it falls below this
constexpr double kWheelTurn = 0.25;  // the rest of a taken turn of the wheel, in seconds

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

// Whether name, without hyphens and ignoring case, spells want.
bool spells(std::string_view name, std::string_view want) {
    std::size_t j = 0;
    for (char c : name) {
        if (c == '-') continue;
        if (j == want.size() || lower(c) != lower(want[j])) return false;
        ++j;
    }
    return j == want.size();
}

bool isTrigger(GamepadAxis a) { return a == GamepadAxis::LeftTrigger || a == GamepadAxis::RightTrigger; }

// The eight modifier keys as bits (Context::modifiersDown_, heldOnReturn_), and both keys of each.
constexpr std::uint8_t modifierBit(Key k) {
    return static_cast<std::uint8_t>(1U << (static_cast<unsigned>(k) - static_cast<unsigned>(Key::LeftShift)));
}
constexpr std::uint8_t kShiftKeys = modifierBit(Key::LeftShift) | modifierBit(Key::RightShift);
constexpr std::uint8_t kCtrlKeys = modifierBit(Key::LeftCtrl) | modifierBit(Key::RightCtrl);
constexpr std::uint8_t kAltKeys = modifierBit(Key::LeftAlt) | modifierBit(Key::RightAlt);
constexpr std::uint8_t kSuperKeys = modifierBit(Key::LeftSuper) | modifierBit(Key::RightSuper);
static_assert(static_cast<int>(Key::RightSuper) - static_cast<int>(Key::LeftShift) == 7);

constexpr std::uint8_t bothSides(Key k) {
    for (const std::uint8_t keys : {kShiftKeys, kCtrlKeys, kAltKeys})
        if (keys & modifierBit(k)) return keys;
    return kSuperKeys;
}

void setBits(std::uint8_t& mask, std::uint8_t bits) { mask = static_cast<std::uint8_t>(mask | bits); }
void clearBits(std::uint8_t& mask, std::uint8_t bits) { mask = static_cast<std::uint8_t>(mask & ~bits); }

// A new press of anything, or a turn of the wheel.
bool isPress(const Event& e) {
    if (const auto* k = std::get_if<KeyEvent>(&e)) return k->down && !k->repeat;
    if (const auto* p = std::get_if<PointerEvent>(&e)) return p->action == PointerAction::Down;
    if (const auto* g = std::get_if<GamepadEvent>(&e)) return g->down && !g->repeat;
    if (const auto* s = std::get_if<ScrollEvent>(&e)) return s->delta.x != 0 || s->delta.y != 0;
    return false;
}

}  // namespace

std::optional<GamepadButton> CapturedInput::button() const {
    if (const auto* b = std::get_if<GamepadButton>(&input)) return *b;
    if (const auto* a = std::get_if<GamepadAxis>(&input)) {
        if (*a == GamepadAxis::LeftTrigger) return GamepadButton::LeftTrigger;
        if (*a == GamepadAxis::RightTrigger) return GamepadButton::RightTrigger;
    }
    return std::nullopt;
}

std::string_view gamepadButtonName(GamepadButton b) {
    const auto i = static_cast<std::size_t>(b);
    return i < kButtonNames.size() ? kButtonNames[i] : std::string_view{};
}

std::optional<GamepadButton> parseGamepadButton(std::string_view name) {
    for (std::size_t i = 0; i < kButtonNames.size(); ++i)
        if (spells(name, kButtonNames[i])) return static_cast<GamepadButton>(i);
    return std::nullopt;
}

void Context::captureNextInput(InputCaptureOptions options, std::function<void(const CapturedInput&)> done) {
    startCapture(nullptr, options, std::move(done));
}

void Context::captureNextInput(Widget& owner, InputCaptureOptions options,
                               std::function<void(const CapturedInput&)> done) {
    captureFor(owner, options, std::move(done), false);
}

void Context::captureFor(Widget& owner, const InputCaptureOptions& options,
                         std::function<void(const CapturedInput&)> done, bool ignoresPads) {
    if (owner.context() != this || tearingDown_) {
        if (done) {
            DispatchGuard guard(*this);
            done(CapturedInput{});
        }
        return;
    }
    startCapture(&owner, options, std::move(done), ignoresPads);
}

void Context::startCapture(const Widget* owner, const InputCaptureOptions& options,
                           std::function<void(const CapturedInput&)> done, bool ignoresPads) {
    const double t = options.timeoutSeconds;
    const double deadline = std::isfinite(t) && t > 0 ? comingTime() + t : 0;
    std::optional<InputCapture> old =
        std::exchange(capture_, InputCapture{options, std::move(done), deadline, owner, {}, ignoresPads});
    // A stick or trigger of a kind it takes that is already held is not taken on its jitter:
    // it is swallowed until it lets go, and the gamepad state lets go of it now (no held
    // direction keeps repeating, no trigger stays down).
    const bool triggers = options.triggers || ignoresPads;
    if (options.sticks || triggers) {
        for (const auto& [pad, axis] : gamepadState_->heldAxes(kRelease)) {
            if (isTrigger(axis) ? !triggers : !options.sticks) continue;
            const CaptureSwallow s{CaptureSwallow::Kind::Axis, pad, static_cast<int>(axis)};
            if (std::find(captureSwallow_.begin(), captureSwallow_.end(), s) == captureSwallow_.end())
                captureSwallow_.push_back(s);
            gamepadState_->neutralize(pad, axis);
        }
    }
    // The replaced capture is told after the new one is in place, so its done may start another.
    if (old && old->done) {
        DispatchGuard guard(*this);
        old->done(CapturedInput{});
    }
}

void Context::cancelInputCapture() {
    if (!capture_) return;
    if (tearingDown_) {  // a widget going with the Context: no callback
        capture_.reset();
        return;
    }
    finishCapture(CapturedInput{});
}

void Context::finishCapture(const CapturedInput& r) {
    std::optional<InputCapture> c = std::exchange(capture_, std::nullopt);
    if (!c || !c->done) return;
    DispatchGuard guard(*this);
    c->done(r);
}

bool Context::captureReaches(const Widget& owner) const {
    if (!owner.window_) return false;
    for (const Widget* x = &owner; x; x = x->parent_)
        if (!x->visible_ || !x->enabled_ || x->dying_ || x->inputExcluded_) return false;
    return owner.window_->inModalRegion(owner, true);  // a toast above the modal can be clicked
}

void Context::checkCaptureOwner() {
    if (!capture_ || !capture_->owner || captureReaches(*capture_->owner)) return;
    if (removalPending(*capture_->owner)) capture_.reset();  // silently, as when it is gone (forget)
    else finishCapture(CapturedInput{});
}

void Context::checkCaptureTimeout() {
    if (capture_ && capture_->deadline > 0 && time_ >= capture_->deadline) finishCapture(CapturedInput{});
}

void Context::swallowRepeats(Key key) {
    const CaptureSwallow s{CaptureSwallow::Kind::KeyRepeat, 0, static_cast<int>(key)};
    if (std::find(captureSwallow_.begin(), captureSwallow_.end(), s) == captureSwallow_.end())
        captureSwallow_.push_back(s);
}

void Context::noteForCapture(const Event& e) {
    const bool press = isPress(e);
    // A modifier that waits for its release was not pressed alone (the rest of a taken turn of the
    // wheel is no use of it, nor is a pad's button that the capture ignores).
    if (capture_ && press && !(capture_->ignoresPads && std::holds_alternative<GamepadEvent>(e)) &&
        !(time_ < wheelSwallowUntil_ && std::holds_alternative<ScrollEvent>(e)))
        capture_->modifier.reset();
    // The modifiers the platform says are up are, whether their ups came or not.
    const auto letGo = [this](const Modifiers& m) {
        if (!m.shift) clearBits(modifiersDown_, kShiftKeys);
        if (!m.ctrl) clearBits(modifiersDown_, kCtrlKeys);
        if (!m.alt) clearBits(modifiersDown_, kAltKeys);
        if (!m.super) clearBits(modifiersDown_, kSuperKeys);
    };
    const auto* k = std::get_if<KeyEvent>(&e);
    if (k && isModifierKey(k->key)) {
        const std::uint8_t bit = modifierBit(k->key);
        heldMods_ = k->mods;
        // Platforms differ on whether a modifier's own event counts it: down, it is held; up, it
        // is when the platform says so and the key of the other side is down.
        if (k->down) {
            setOwnFlag(heldMods_, k->key, true);
            setBits(modifiersDown_, bit);
        } else {
            clearBits(modifiersDown_, bit);
            if (!(modifiersDown_ & bothSides(k->key))) setOwnFlag(heldMods_, k->key, false);
        }
        letGo(heldMods_);
        if (press) {
            // Its first down since the focus came is the platform's, its next one the user's.
            if (focusReturning_ && !(heldOnReturn_ & bit)) setBits(heldOnReturn_, bit);
            else clearBits(heldOnReturn_, bit);
        } else if (!k->down && (heldOnReturn_ & bit)) {
            clearBits(heldOnReturn_, bit);
            focusReturning_ = false;  // the user let it go: what follows is the user's
        }
        return;
    }
    if (press) focusReturning_ = false;
    const auto* p = std::get_if<PointerEvent>(&e);
    if (k) heldMods_ = k->mods;
    else if (p && p->action != PointerAction::Leave && p->action != PointerAction::Cancel) heldMods_ = p->mods;
    else return;
    letGo(heldMods_);
}

bool Context::captureEvent(const Event& e, Window* target) {
    // A capture that the last one's done started for an owner out of reach takes nothing either: it
    // ends at the next checkCaptureOwner().
    const bool take = target && (!capture_ || !capture_->owner || captureReaches(*capture_->owner));
    using Kind = CaptureSwallow::Kind;
    const bool wheelSwallowed = time_ < wheelSwallowUntil_;
    // The modifiers of a result: those held, without k's own when k is a modifier itself.
    auto modsFor = [this](Modifiers m, Key k = Key::Unknown) {
        if (!capture_->options.combinations) return Modifiers{};
        setOwnFlag(m, k, false);
        m.primary = primaryModifier(m, appleModifiers_);
        return m;
    };
    auto swallowed = [this](Kind k, int pad, int code) {
        return std::find(captureSwallow_.begin(), captureSwallow_.end(), CaptureSwallow{k, pad, code}) !=
               captureSwallow_.end();
    };
    auto forget = [this](Kind k, int pad, int code) { std::erase(captureSwallow_, CaptureSwallow{k, pad, code}); };
    auto swallow = [this](Kind k, int pad, int code) { captureSwallow_.push_back({k, pad, code}); };

    if (auto* g = std::get_if<GamepadEvent>(&e)) {
        const int code = static_cast<int>(g->button);
        if (swallowed(Kind::Button, g->gamepadId, code)) {
            if (!g->down) forget(Kind::Button, g->gamepadId, code);
            return true;
        }
        if (!take || !capture_ || !g->down || g->repeat || g->gamepadId == kVirtualGamepadId) return false;
        const bool trigger = g->button == GamepadButton::LeftTrigger || g->button == GamepadButton::RightTrigger;
        const bool cancels = g->button == GamepadButton::Back && capture_->options.backCancels;
        if (trigger && !capture_->options.triggers && !capture_->ignoresPads) return false;
        swallow(Kind::Button, g->gamepadId, code);
        if (capture_->ignoresPads && !cancels) return true;
        CapturedInput r;
        r.gamepadId = g->gamepadId;
        if (!cancels) r.input = g->button;
        finishCapture(r);
        return true;
    }
    if (auto* k = std::get_if<KeyEvent>(&e)) {
        if (const int repeats = static_cast<int>(k->key); swallowed(Kind::KeyRepeat, 0, repeats)) {
            if (k->down && k->repeat) return true;
            forget(Kind::KeyRepeat, 0, repeats);  // its up, or a new press whose up was lost
        }
        // A key without a Key goes by its place, so two of them are told apart.
        const bool named = k->key != Key::Unknown;
        const Kind kind = named ? Kind::Key : Kind::KeyPlace;
        const Key id = named ? k->key : k->position;
        const int code = static_cast<int>(id);
        const bool silent = detail::doesNothingAlone(id);  // it types nothing
        if (swallowed(kind, 0, code)) {
            if (k->down && k->repeat) {
                if (!silent) swallowText_ = true;  // a swallowed repeat types too
                return true;
            }
            forget(kind, 0, code);  // its up, or a new press whose up was lost
            if (!k->down) {
                if (!silent) swallowText_ = false;
                if (!capture_ || capture_->modifier != k->key) return true;
                capture_->modifier.reset();
                if (!take) return true;
                CapturedInput r;
                r.input = k->key;
                r.mods = modsFor(k->mods, k->key);
                r.position = k->position;
                finishCapture(r);
                return true;
            }
        }
        if (k->down) swallowText_ = false;  // another key: its text is its own
        if (!take || !capture_ || !k->down || k->repeat) return false;
        const InputCaptureOptions& o = capture_->options;
        if (silent && !(named && o.keys && o.modifierKeys)) return false;
        // Held since before the focus came: not pressed now (keyboardFocusGained).
        if (isModifierKey(id) && (heldOnReturn_ & modifierBit(id))) return false;
        const bool cancels =
            (k->key == Key::Back && o.backCancels) || (k->key == Key::Escape && (!o.keys || o.escapeCancels));
        if (!cancels && !o.keys) return false;
        swallow(kind, 0, code);
        if (isModifierKey(k->key) && o.combinations) {
            capture_->modifier = k->key;  // taken at its release, unless something is pressed first
            return true;
        }
        if (!silent) swallowText_ = true;
        CapturedInput r;
        if (!cancels) {
            r.input = k->key;
            r.mods = modsFor(k->mods);
            r.position = k->position;
        }
        finishCapture(r);
        return true;
    }
    if (const auto* p = std::get_if<PointerEvent>(&e)) {
        if (p->type != PointerType::Mouse) return false;
        if (p->action == PointerAction::Cancel) {  // every button of it let go; the Cancel routes
            std::erase_if(captureSwallow_, [](const CaptureSwallow& s) { return s.kind == Kind::Mouse; });
            return false;
        }
        if (p->action == PointerAction::Up && swallowed(Kind::Mouse, 0, p->button)) {
            forget(Kind::Mouse, 0, p->button);
            return true;
        }
        if (p->action != PointerAction::Down) return false;
        forget(Kind::Mouse, 0, p->button);  // a new press whose up was lost
        const auto takes = [&] { return capture_ && capture_->options.mouse; };
        if (!take || !takes() || p->button < 0 || p->button > static_cast<int>(MouseButton::Forward)) return false;
        endHeldMousePress(*p);
        if (!takes()) return false;  // its handlers ended the capture
        swallow(Kind::Mouse, 0, p->button);
        // The second press of a double click that began before the capture. The window only has
        // clicks from before it: a press during it is taken, which starts the count again.
        PointerEvent inLayout = *p;
        inLayout.pos = p->pos * (1.0f / userScale());
        if (target->countClick(inLayout) > 1) return true;
        forgetClicks(*p);
        CapturedInput r;
        r.input = static_cast<MouseButton>(p->button);
        r.mods = modsFor(p->mods);
        finishCapture(r);
        return true;
    }
    if (const auto* s = std::get_if<ScrollEvent>(&e)) {
        if (wheelSwallowed) return true;
        const std::optional<WheelDirection> way = detail::wheelDirection(s->delta);
        if (!take || !capture_ || !capture_->options.wheel || !way) return false;
        wheelSwallowUntil_ = time_ + kWheelTurn;
        CapturedInput r;
        r.input = *way;
        r.mods = modsFor(s->mods);
        finishCapture(r);
        return true;
    }
    if (std::holds_alternative<TextInputEvent>(e)) return std::exchange(swallowText_, false);
    if (auto* a = std::get_if<GamepadAxisEvent>(&e)) {
        if (a->gamepadId == kVirtualGamepadId) return false;
        const int code = static_cast<int>(a->axis);
        if (swallowed(Kind::Axis, a->gamepadId, code)) {
            if (std::fabs(a->value) >= kRelease) return true;
            forget(Kind::Axis, a->gamepadId, code);
            return false;  // the release routes, so the axis reads centred again
        }
        if (!take || !capture_ || std::fabs(a->value) < kTake) return false;
        const InputCaptureOptions& o = capture_->options;
        CapturedInput r;
        r.gamepadId = a->gamepadId;
        if (isTrigger(a->axis)) {
            if (!o.triggers && !capture_->ignoresPads) return false;
            r.input = a->axis;
        } else {
            if (!o.sticks) return false;
            const bool left = a->axis == GamepadAxis::LeftX || a->axis == GamepadAxis::LeftY;
            const bool x = a->axis == GamepadAxis::LeftX || a->axis == GamepadAxis::RightX;
            const NavDirection d = x ? (a->value < 0 ? NavDirection::Left : NavDirection::Right)
                                     : (a->value < 0 ? NavDirection::Up : NavDirection::Down);
            r.input = StickDirection{left ? GamepadStick::Left : GamepadStick::Right, d};
        }
        swallow(Kind::Axis, a->gamepadId, code);
        gamepadState_->neutralize(a->gamepadId, a->axis);  // no held direction or trigger stays
        if (capture_->ignoresPads) return true;
        finishCapture(r);
        return true;
    }
    return false;
}

}  // namespace wb
