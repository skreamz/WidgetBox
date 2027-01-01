// InputBinding, and KeyBindingButton: a ButtonPrompt for one that captures a new one when activated.
#include "widgetbox/input_binding.hpp"

#include <array>
#include <cstddef>
#include <utility>

#include "key_names.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/backend.hpp"
#include "widgetbox/button_prompt.hpp"
#include "widgetbox/strings.hpp"

namespace wb {

namespace {

// The names of the mouse in files, and the texts shown, by the enums' values.
struct MouseRow {
    std::string_view saved;
    StringId shown;
};
constexpr std::array<MouseRow, 5> kButtons = {{{"Mouse Primary", StringId::MousePrimary},
                                               {"Mouse Middle", StringId::MouseMiddle},
                                               {"Mouse Secondary", StringId::MouseSecondary},
                                               {"Mouse Back", StringId::MouseBack},
                                               {"Mouse Forward", StringId::MouseForward}}};
constexpr std::array<MouseRow, 4> kWheel = {{{"Wheel Up", StringId::WheelUp},
                                             {"Wheel Down", StringId::WheelDown},
                                             {"Wheel Left", StringId::WheelLeft},
                                             {"Wheel Right", StringId::WheelRight}}};
static_assert(kButtons.size() == static_cast<std::size_t>(MouseButton::Forward) + 1);
static_assert(kWheel.size() == static_cast<std::size_t>(WheelDirection::Right) + 1);

// The row of a button or a way of the wheel; null for a key, and a value that is none.
const MouseRow* mouseRow(const InputBinding& b) {
    if (const auto* m = std::get_if<MouseButton>(&b.input))
        if (const auto i = static_cast<std::size_t>(*m); i < kButtons.size()) return &kButtons[i];
    if (const auto* w = std::get_if<WheelDirection>(&b.input))
        if (const auto i = static_cast<std::size_t>(*w); i < kWheel.size()) return &kWheel[i];
    return nullptr;
}

// The flag of a modifier's name in files.
bool* modifierFlag(Modifiers& m, std::string_view name) {
    if (detail::equalsNoCase(name, "Ctrl")) return &m.ctrl;
    if (detail::equalsNoCase(name, "Alt")) return &m.alt;
    if (detail::equalsNoCase(name, "Shift")) return &m.shift;
    if (detail::equalsNoCase(name, "Super")) return &m.super;
    return nullptr;
}

bool holds(const Modifiers& held, const Modifiers& need) {
    return (!need.shift || held.shift) && (!need.ctrl || held.ctrl) && (!need.alt || held.alt) &&
           (!need.super || held.super);
}

bool sameModifiers(const Modifiers& a, const Modifiers& b) {
    return a.shift == b.shift && a.ctrl == b.ctrl && a.alt == b.alt && a.super == b.super;
}

bool nothing(const InputBinding& b) {
    const Key* const key = std::get_if<Key>(&b.input);
    return key && *key == Key::Unknown;
}

// b.mods without the own flag of a modifier key. A place has none: which key is there is the
// keyboard's to say.
Modifiers withoutOwnFlag(const InputBinding& b) {
    Modifiers m = b.mods;
    if (const Key* const key = std::get_if<Key>(&b.input); key && !b.physical) detail::setOwnFlag(m, *key, false);
    return m;
}

// The key of an event or a capture, or its place. A host that tells no place has the key stand for it.
Key placeOr(Key position, Key key, bool physical) {
    return physical && position != Key::Unknown ? position : key;
}

}  // namespace

bool InputBinding::matches(const Event& e) const {
    if (const Key* key = std::get_if<Key>(&input)) {
        const auto* k = std::get_if<KeyEvent>(&e);
        if (!k || *key == Key::Unknown || placeOr(k->position, k->key, physical) != *key) return false;
        if (!k->down) return true;
        Modifiers need = mods;
        detail::setOwnFlag(need, k->key, false);  // the key pressed, not the place's name
        return !k->repeat && holds(k->mods, need);
    }
    if (const auto* button = std::get_if<MouseButton>(&input)) {
        const auto* p = std::get_if<PointerEvent>(&e);
        if (!p || p->type != PointerType::Mouse) return false;
        if (p->action == PointerAction::Cancel) return true;
        if (p->button != static_cast<int>(*button)) return false;
        return p->action == PointerAction::Up || (p->action == PointerAction::Down && holds(p->mods, mods));
    }
    const auto* s = std::get_if<ScrollEvent>(&e);
    return s && detail::wheelDirection(s->delta) == std::get<WheelDirection>(input) && holds(s->mods, mods);
}

std::string InputBinding::text(bool apple, const Strings& strings, PlatformBackend* platform) const {
    std::string out;
    if (nothing(*this)) return out;
    const Key* const key = std::get_if<Key>(&input);
    const Key shown = !key ? Key::Unknown : physical && platform ? platform->keyAt(*key) : *key;
    Modifiers held = mods;
    detail::setOwnFlag(held, shown, false);
    detail::appendModifierText(out, held, apple, strings);
    if (const MouseRow* row = mouseRow(*this)) return out += strings.get(row->shown);
    if (key && physical && platform)
        if (const std::string label = platform->keyLabel(*key); !label.empty()) return out += label;
    detail::appendKeyText(out, shown, strings);
    return out;
}

std::string InputBinding::save() const {
    const Key* key = std::get_if<Key>(&input);
    const MouseRow* row = mouseRow(*this);
    const std::string_view name = key ? detail::keyName(*key) : row ? row->saved : std::string_view{};
    if (name.empty()) return {};
    std::string out;
    const Modifiers held = withoutOwnFlag(*this);
    if (held.ctrl) out += "Ctrl+";
    if (held.alt) out += "Alt+";
    if (held.shift) out += "Shift+";
    if (held.super) out += "Super+";
    if (key && physical) out += '@';
    return out += name;
}

std::optional<InputBinding> InputBinding::parse(std::string_view saved) {
    InputBinding b;
    // No name holds a '+'.
    for (auto plus = saved.find('+'); plus != std::string_view::npos; plus = saved.find('+')) {
        bool* const flag = modifierFlag(b.mods, saved.substr(0, plus));
        if (!flag || *flag) return std::nullopt;
        *flag = true;
        saved.remove_prefix(plus + 1);
    }
    if (saved.starts_with('@')) {
        b.physical = true;
        saved.remove_prefix(1);
    } else {
        for (std::size_t i = 0; i < kButtons.size(); ++i)
            if (detail::equalsNoCase(saved, kButtons[i].saved)) b.input = static_cast<MouseButton>(i);
        for (std::size_t i = 0; i < kWheel.size(); ++i)
            if (detail::equalsNoCase(saved, kWheel[i].saved)) b.input = static_cast<WheelDirection>(i);
        if (!std::holds_alternative<Key>(b.input)) return b;
    }
    const std::optional<Key> key = detail::keyFromName(saved);
    if (!key || !detail::equalsNoCase(saved, detail::keyName(*key))) return std::nullopt;
    b.input = *key;
    return b;
}

std::optional<InputBinding> InputBinding::from(const CapturedInput& c, bool physical) {
    InputBinding b;
    b.mods = c.mods;
    b.mods.primary = false;
    if (const Key* key = std::get_if<Key>(&c.input)) {
        b.physical = physical || *key == Key::Unknown;
        const Key bound = placeOr(c.position, *key, b.physical);
        if (bound == Key::Unknown) return std::nullopt;
        b.input = bound;
    } else if (const auto* m = std::get_if<MouseButton>(&c.input)) {
        b.input = *m;
    } else if (const auto* w = std::get_if<WheelDirection>(&c.input)) {
        b.input = *w;
    } else {
        return std::nullopt;
    }
    return b;
}

bool operator==(const InputBinding& a, const InputBinding& b) {
    if (nothing(a) || nothing(b)) return nothing(a) && nothing(b);
    return a.input == b.input && sameModifiers(withoutOwnFlag(a), withoutOwnFlag(b)) &&
           (a.physical == b.physical || !std::holds_alternative<Key>(a.input));
}

// --- KeyBindingButton ------------------------------------------------------------------------

KeyBindingButton::KeyBindingButton(std::optional<InputBinding> binding)
    : Button({}), binding_(binding), capture_(*this, StringId::KeyBindingCapturing) {
    capture_.options = {.keys = true,
                        .mouse = true,
                        .wheel = true,
                        .modifierKeys = true,
                        .combinations = true,
                        .escapeCancels = true};
    prompt_ = &add<ButtonPrompt>(binding.value_or(InputBinding{}));
    if (!binding) prompt_->setBinding(std::nullopt);
    capture_.setUnbound(unbound());
}

KeyBindingButton::~KeyBindingButton() = default;

bool KeyBindingButton::unbound() const { return !binding_ || nothing(*binding_); }

KeyBindingButton& KeyBindingButton::setBinding(std::optional<InputBinding> b) {
    binding_ = b;
    prompt_->setBinding(b);
    capture_.setUnbound(unbound());
    return *this;
}

KeyBindingButton& KeyBindingButton::setCapturingText(std::string text) {
    capture_.setText(std::move(text));
    return *this;
}

void KeyBindingButton::activate() {
    capture_.start(
        *prompt_, [this](const CapturedInput& r) { captured.emit(InputBinding::from(r, physical_)); },
        true);
}

void KeyBindingButton::describeAccessibility(AccessInfo& out) const {
    Button::describeAccessibility(out);
    capture_.describeAccessibility(out, *prompt_, hasAccessibleNameOverride());
}

void KeyBindingButton::internalDescribeInvalid(std::string& out, const std::string& reason) const {
    capture_.describeWith(out, reason, *prompt_, hasAccessibleNameOverride());
}

void KeyBindingButton::internalDescribeApp(std::string& out, const std::string& app) const {
    capture_.describeWith(out, app, *prompt_, hasAccessibleNameOverride());
}

void KeyBindingButton::stringsChanged() {
    Button::stringsChanged();
    capture_.stringsChanged();
}

void KeyBindingButton::arrange(Rect r) {
    Button::arrange(r);
    if (capture_.outdated()) requestAfterLayout();
}

void KeyBindingButton::afterLayout() {
    Button::afterLayout();
    capture_.afterLayout();
}

}  // namespace wb
