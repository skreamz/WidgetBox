#include "widgetbox/accessibility.hpp"
#include "widgetbox/button_prompt.hpp"

#include <algorithm>
#include <cmath>

#include "prompt_glyphs.hpp"
#include "skin_paint.hpp"
#include "widget_text.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"

namespace wb {

namespace {
constexpr float kIconHeightEm = 1.5f;
constexpr float kPillPadEm = 0.7f;  // text padding in a pill or keycap, in icon heights
}  // namespace

struct ButtonPrompt::Shown {
    enum class Kind { Nothing, ThemeIcon, Glyph, Keycap } kind = Kind::Nothing;
    const NineSlice* icon = nullptr;
    detail::PromptGlyph glyph{};
    InputFamily family = InputFamily::Gamepad;
};

ButtonPrompt::ButtonPrompt(GamepadButton button, std::string text) : button_(button) {
    Widget::setLabel(std::move(text));
}

ButtonPrompt::ButtonPrompt(Shortcut key, std::string text) : key_(key), family_(InputFamily::KeyboardMouse) {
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
    Widget::setLabel(command_->plainLabel());
    refresh();
}

void ButtonPrompt::commandRemoved() {
    command_ = nullptr;
    changedConn_ = {};
    removedConn_ = {};
    button_.reset();
    key_.reset();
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
    if (key_ == k) return *this;
    key_ = k;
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
    Shown s;
    s.family = shownFamily();
    const Theme& th = theme();
    switch (s.family) {
    case InputFamily::KeyboardMouse:
        if (!key_) break;
        if (const NineSlice* icon = th.promptIcon(key_->key)) {
            s.kind = Shown::Kind::ThemeIcon;
            s.icon = icon;
        } else {
            s.kind = Shown::Kind::Keycap;
        }
        break;
    case InputFamily::Touch:
        if (button_)
            if (const NineSlice* icon = th.promptIcon(InputFamily::Touch, *button_)) {
                s.kind = Shown::Kind::ThemeIcon;
                s.icon = icon;
            }
        break;
    default:
        if (!button_) break;
        if (const NineSlice* icon = th.promptIcon(s.family, *button_)) {
            s.kind = Shown::Kind::ThemeIcon;
            s.icon = icon;
        } else {
            s.kind = Shown::Kind::Glyph;
            s.glyph = detail::promptGlyph(s.family, *button_);
        }
        break;
    }
    if (s.kind == Shown::Kind::Keycap) refreshKeyText();
    return s;
}

void ButtonPrompt::refreshKeyText() const {
    const bool apple = context() && context()->appleModifiers();
    if (keyTextApple_ != static_cast<int>(apple) || keyTextFor_ != *key_) {
        keyText_ = key_->text(apple);
        keyTextApple_ = static_cast<int>(apple);
        keyTextFor_ = *key_;
    }
}

namespace {
const char* shapeName(detail::PromptGlyph::Kind k) {
    using K = detail::PromptGlyph::Kind;
    switch (k) {
    case K::Cross: return "Cross";
    case K::Circle: return "Circle";
    case K::Square: return "Square";
    case K::Triangle: return "Triangle";
    default: return "";
    }
}
const char* dpadName(GamepadButton b) {
    switch (b) {
    case GamepadButton::DPadUp: return "D-pad Up";
    case GamepadButton::DPadDown: return "D-pad Down";
    case GamepadButton::DPadLeft: return "D-pad Left";
    default: return "D-pad Right";
    }
}
}  // namespace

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
    case Shown::Kind::Glyph: {
        const GamepadButton b = *button_;
        if (s.family == InputFamily::KeyboardMouse || s.family == InputFamily::Touch) {
            const auto g = detail::promptGlyph(InputFamily::Gamepad, b);
            if (g.kind == detail::PromptGlyph::Kind::Text) out.assign(g.text);
            else out.assign(dpadName(b));
            return;
        }
        const auto g = detail::promptGlyph(s.family, b);
        if (g.kind == detail::PromptGlyph::Kind::Text) out.assign(g.text);
        else if (g.kind == detail::PromptGlyph::Kind::Dpad) out.assign(dpadName(b));
        else out.assign(shapeName(g.kind));
        return;
    }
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
    float iw = h;
    const TextOptions none;
    if (s.kind == Shown::Kind::Keycap) {
        iw = std::max(h, detail::measureText(*this, keyText_, none).w + h * kPillPadEm);
    } else if (s.kind == Shown::Kind::Glyph && s.glyph.kind == detail::PromptGlyph::Kind::Text && s.glyph.pill) {
        iw = std::max(h, detail::measureText(*this, s.glyph.text, none).w + h * kPillPadEm);
    }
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
    const Rect box{content.x, content.y + (content.h - h) / 2, iconW_, h};
    const ThemeTokens& tk = theme().tokens();
    const TextOptions none;
    switch (s.kind) {
    case Shown::Kind::ThemeIcon: detail::paintMarkImage(p, *this, 0, *s.icon, box, st, 1.f, false); break;
    case Shown::Kind::Keycap:
        detail::paintPromptPlate(p, tk, box);
        detail::paintText(p, *this, keyText_, box, tk.palette.text, none, Align::Center);
        break;
    case Shown::Kind::Glyph:
        detail::paintPromptGlyph(p, tk, box, s.glyph, [&](Rect r, Color c) {
            detail::paintText(p, *this, s.glyph.text, r, c, none, Align::Center);
        });
        break;
    case Shown::Kind::Nothing: break;
    }
    if (!label().empty()) {
        const float x = box.x + box.w + tk.controlPadX / 2;
        detail::paintText(p, *this, label(), {x, content.y, std::max(0.f, content.x + content.w - x), content.h},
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
