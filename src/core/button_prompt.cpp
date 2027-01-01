#include "widgetbox/accessibility.hpp"
#include "widgetbox/button_prompt.hpp"

#include <algorithm>
#include <cmath>

#include "key_names.hpp"
#include "mirror.hpp"
#include "own_text.hpp"
#include "prompt_glyphs.hpp"
#include "skin_paint.hpp"
#include "widget_text.hpp"
#include "widgetbox/backend.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"

namespace wb {

namespace {
constexpr float kIconHeightEm = 1.5f;

// The key whose icon says all that b is; Unknown when none does: for the mouse, with modifiers but a
// modifier key's own, and for a place where a character without a Key is printed.
Key iconKey(const InputBinding& b, PlatformBackend* platform) {
    const Key* const key = std::get_if<Key>(&b.input);
    if (!key) return Key::Unknown;
    const Key printed = b.physical && platform ? platform->keyAt(*key) : *key;
    Modifiers held = b.mods;
    detail::setOwnFlag(held, printed, false);
    if (held.shift || held.ctrl || held.alt || held.super) return Key::Unknown;
    if (!b.physical || !platform) return printed;
    const std::string label = platform->keyLabel(*key);
    return label.empty() || label == detail::keyName(printed) ? printed : Key::Unknown;
}
}  // namespace

struct ButtonPrompt::Shown : detail::PromptShown {};

ButtonPrompt::ButtonPrompt(GamepadButton button, std::string text) : button_(button) {
    Widget::setLabel(std::move(text));
}

ButtonPrompt::ButtonPrompt(Shortcut key, std::string text) : key_(key), family_(InputFamily::KeyboardMouse) {
    Widget::setLabel(std::move(text));
}

ButtonPrompt::ButtonPrompt(InputBinding binding, std::string text)
    : binding_(binding), family_(InputFamily::KeyboardMouse) {
    Widget::setLabel(std::move(text));
}

ButtonPrompt::ButtonPrompt(Command& command) : command_(&command) {
    changedConn_ = command.changed.connect([this] { syncFromCommand(); });
    removedConn_ = command.removed.connect([this] { commandRemoved(); });
    button_ = command.gamepadButton();
    key_ = command.shortcut();
    Widget::setLabel(command.plainLabel());
}

ButtonPrompt::~ButtonPrompt() = default;

void ButtonPrompt::syncFromCommand() {
    if (!command_) return;
    button_ = command_->gamepadButton();
    key_ = command_->shortcut();
    binding_.reset();
    keyTextApple_ = -1;
    Widget::setLabel(command_->plainLabel());
    refresh();
}

void ButtonPrompt::commandRemoved() {
    command_ = nullptr;
    changedConn_ = {};
    removedConn_ = {};
    button_.reset();
    key_.reset();
    binding_.reset();
    Widget::setLabel({});
    refresh();
}

ButtonPrompt& ButtonPrompt::setButton(std::optional<GamepadButton> b) {
    if (button_ == b) return *this;
    button_ = b;
    refresh();
    return *this;
}

ButtonPrompt& ButtonPrompt::setKey(std::optional<Shortcut> k) {
    if (key_ == k && !binding_) return *this;
    key_ = k;
    binding_.reset();
    keyTextApple_ = -1;
    refresh();
    return *this;
}

ButtonPrompt& ButtonPrompt::setBinding(std::optional<InputBinding> b) {
    // The same place again may be printed otherwise now.
    if (binding_ == b && !key_ && !(b && b->physical)) return *this;
    binding_ = b;
    key_.reset();
    keyTextApple_ = -1;
    refresh();
    return *this;
}

ButtonPrompt& ButtonPrompt::setLabel(std::string text) {
    if (label() == text) return *this;
    Widget::setLabel(std::move(text));
    refresh();
    return *this;
}

ButtonPrompt& ButtonPrompt::setFamily(std::optional<InputFamily> f) {
    if (family_ == f) return *this;
    family_ = f;
    followFamily();
    refresh();
    return *this;
}

InputFamily ButtonPrompt::shownFamily() const {
    if (family_) return *family_;
    const Context* c = context();
    return c ? c->inputFamily() : InputFamily::KeyboardMouse;
}

void ButtonPrompt::windowChanged(Window* /*old*/) { followFamily(); }

// Follows the Context's family while unpinned. A widget added to a window gets no hook, so the
// first measure (every widget in a window is measured before it paints) connects it.
void ButtonPrompt::followFamily() {
    Context* c = context();
    if (!c || family_) {
        familyConn_ = {};
        followed_ = nullptr;
    } else if (followed_ != c) {
        followed_ = c;
        familyConn_ = c->inputFamilyChanged.connect([this](InputFamily) { refresh(); });
    }
}

// A change of what is shown: relayout (the prompt's ancestors only) when its size changes, else
// just repaint.
void ButtonPrompt::refresh() {
    if (!context()) {
        invalidateLayout();
        return;
    }
    const Size now = naturalSize();
    if (now == lastSize_) invalidatePaint();
    else invalidateLayout();
}

ButtonPrompt::Shown ButtonPrompt::resolve() const {
    if (binding_ && shownFamily() == InputFamily::KeyboardMouse) {
        refreshKeyText();
        Shown s;
        s.family = InputFamily::KeyboardMouse;
        if (keyText_.empty()) return s;  // nothing is bound
        s.icon = iconKey_ == Key::Unknown ? nullptr : theme().promptIcon(iconKey_);
        s.kind = s.icon ? Shown::Kind::ThemeIcon : Shown::Kind::Keycap;
        return s;
    }
    Shown s{detail::resolvePrompt(theme(), detail::stringsOf(*this), shownFamily(), button_, key_)};
    if (s.kind == Shown::Kind::Keycap) refreshKeyText();
    return s;
}

void ButtonPrompt::refreshKeyText() const {
    const Context* const c = context();
    const bool apple = c && c->appleModifiers();
    PlatformBackend* const platform = c ? c->platform() : nullptr;
    if (keyTextApple_ == static_cast<int>(apple) && keyTextPlatform_ == platform &&
        !detail::textOutdated(keyTextFrom_, *this))
        return;
    const Strings& strings = detail::stringsOf(*this);
    keyText_ = binding_ ? binding_->text(apple, strings, platform) : key_->text(apple, strings);
    iconKey_ = binding_ ? iconKey(*binding_, platform) : Key::Unknown;
    detail::noteTable(keyTextFrom_, *this);
    keyTextApple_ = static_cast<int>(apple);
    keyTextPlatform_ = platform;
}

std::string ButtonPrompt::accessibleName() const {
    std::string name;
    accessibleNameInto(name);
    return name;
}

// Assigns (out keeps its capacity): the describe of every repaint allocates nothing once warm.
void ButtonPrompt::accessibleNameInto(std::string& out) const {
    if (!label().empty()) {
        out.assign(label());
        return;
    }
    out.clear();
    const Shown s = resolve();
    switch (s.kind) {
    case Shown::Kind::Nothing: return;
    case Shown::Kind::Keycap: out.assign(keyText_); return;
    case Shown::Kind::ThemeIcon:
        if (s.family == InputFamily::KeyboardMouse) {
            refreshKeyText();
            out.assign(keyText_);
            return;
        }
        [[fallthrough]];
    case Shown::Kind::Glyph: detail::promptButtonName(detail::stringsOf(*this), s.family, *button_, out); return;
    }
}

// The border-box size, and the icon's width in `iconWidth` (0 when nothing shows).
Size ButtonPrompt::naturalSize(float* iconWidth) const {
    if (iconWidth) *iconWidth = 0;
    if (!context()) return {0, 0};
    const Shown s = resolve();
    if (s.kind == Shown::Kind::Nothing) return {0, 0};
    const Style& st = style();
    const float h = kIconHeightEm * st.fontSize;
    const float iw = detail::promptIconWidth(*this, st, s, keyText_, h);
    const TextOptions none;
    if (iconWidth) *iconWidth = iw;
    float w = iw, ht = h;
    if (!label().empty()) {
        const Size t = detail::measureText(*this, label(), none);
        w += theme().tokens().controlPadX / 2 + t.w;
        ht = std::max(ht, t.h);
    }
    return {w + st.padding.left + st.padding.right, ht + st.padding.top + st.padding.bottom};
}

Size ButtonPrompt::measure(Size /*available*/) {
    followFamily();
    lastSize_ = naturalSize(&iconW_);
    return lastSize_;
}

void ButtonPrompt::paintContent(Painter& p) {
    if (!context() || (lastSize_.w <= 0 && lastSize_.h <= 0)) return;
    const Shown s = resolve();
    if (s.kind == Shown::Kind::Nothing) return;
    const Style& st = style();
    const Rect content = bounds().inset(st.padding);
    const float h = kIconHeightEm * st.fontSize;
    const Rect box{content.x, content.y + (content.h - h) / 2, iconW_, h};  // left to right, as `content`
    const ThemeTokens& tk = theme().tokens();
    const TextOptions none;
    detail::paintPromptIcon(p, *this, st, s, keyText_, mirrored(box));
    if (!label().empty()) {
        const float x = box.x + box.w + tk.controlPadX / 2;
        detail::paintText(p, *this, label(),
                          mirrored({x, content.y, std::max(0.f, content.x + content.w - x), content.h}),
                          st.foreground, none, Align::Start);
    }
}

// --- Accessibility ---------------------------------------------------------------------------

void ButtonPrompt::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    accessibleNameInto(out.name);
    // Nothing shown: decoration, left out (as an unnamed Image), unless the app named it.
    if (out.name.empty() && !hasAccessibleNameOverride() && out.actions.bits == 0) out.role = AccessRole::Generic;
}

}  // namespace wb
