// BindingButton: a ButtonPrompt for a gamepad binding that captures a new one when activated.
#include "widgetbox/binding_button.hpp"

#include <utility>

#include "gamepad_state.hpp"
#include "own_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"

namespace wb {

BindingButton::BindingButton(std::optional<GamepadButton> binding)
    : Button({}), binding_(binding), capturingText_(detail::englishStrings().get(StringId::BindingCapturing)) {
    prompt_ = &add<ButtonPrompt>(binding.value_or(GamepadButton::A));
    if (!binding) prompt_->setButton(std::nullopt);
    prompt_->setFamily(InputFamily::Gamepad);  // a pad glyph until a Context says which
}

// Its capture, owned by it, goes silently with it (Context::forget).
BindingButton::~BindingButton() = default;

BindingButton& BindingButton::setBinding(std::optional<GamepadButton> b) {
    if (binding_ == b) return *this;
    binding_ = b;
    prompt_->setButton(b);
    return *this;
}

BindingButton& BindingButton::setCapturingText(std::string text) {
    if (appCapturingText_ && capturingText_ == text) return *this;
    appCapturingText_ = true;
    capturingText_ = std::move(text);
    if (capturing_) setText(capturingText_);
    return *this;
}

// A copy, for a caller may keep the reference: the next setStrings frees the table.
const std::string& BindingButton::capturingText() const {
    if (!appCapturingText_ && detail::textOutdated(capturingFrom_, *this)) {
        capturingText_ = detail::stringsOf(*this).get(StringId::BindingCapturing);
        detail::noteTable(capturingFrom_, *this);
    }
    return capturingText_;
}

void BindingButton::stringsChanged() {
    const std::string& text = capturingText();  // also for who keeps the reference
    if (capturing_) detail::OwnText::text(*this, text);
}

void BindingButton::windowChanged(Window* /*old*/) { followFamily(); }

// A widget added to a window gets no hook, so the first measure or arrange connects it (a
// layout may arrange a child without measuring it).
void BindingButton::followFamily() {
    Context* c = context();
    if (followed_ == c) return;
    followed_ = c;
    familyConn_ = {};
    activeConn_ = {};
    if (!c) return;
    familyConn_ = c->inputFamilyChanged.connect([this](InputFamily) { refreshFamily(); });
    activeConn_ = c->activeGamepadChanged.connect([this](int) { refreshFamily(); });
    refreshFamily();
}

// A pad family: the Context's, else the active pad's, else the generic one.
void BindingButton::refreshFamily() {
    const Context* c = context();
    if (!c) return;
    InputFamily f = c->inputFamily();
    if (f == InputFamily::KeyboardMouse || f == InputFamily::Touch) {
        f = InputFamily::Gamepad;
        if (const std::optional<int> id = c->activeGamepad())
            for (const GamepadInfo& g : c->gamepads())
                if (g.id == *id) f = detail::padTypeFamily(g.type);
    }
    prompt_->setFamily(f);
}

Size BindingButton::measure(Size available) {
    followFamily();
    return Button::measure(available);
}

void BindingButton::arrange(Rect r) {
    followFamily();
    Button::arrange(r);
}

void BindingButton::activate() {
    Context* c = context();
    if (capturing_ || !c) return;
    capturing_ = true;
    prompt_->setVisible(false);
    detail::OwnText::reclaim(*this, detail::OwnText::Text);  // finish() sets it empty
    detail::OwnText::text(*this, capturingText());
    c->captureNextInput(*this, options_, [this](const CapturedInput& r) { finish(r); });
}

void BindingButton::finish(const CapturedInput& r) {
    capturing_ = false;
    prompt_->setVisible(true);
    setText({});
    captured.emit(r);
}

void BindingButton::describeAccessibility(AccessInfo& out) const {
    Button::describeAccessibility(out);
    if (!label().empty() || capturing_) return;
    if (std::string name = prompt_->accessibleName(); !name.empty()) out.name = std::move(name);
}

}  // namespace wb
