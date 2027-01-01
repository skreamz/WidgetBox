// BindingButton: a ButtonPrompt for a gamepad binding that captures a new one when activated.
#include "widgetbox/binding_button.hpp"

#include <utility>

#include "gamepad_state.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"

namespace wb {

BindingButton::BindingButton(std::optional<GamepadButton> binding)
    : Button({}), binding_(binding), capture_(*this, StringId::BindingCapturing) {
    prompt_ = &add<ButtonPrompt>(binding.value_or(GamepadButton::A));
    if (!binding) prompt_->setButton(std::nullopt);
    prompt_->setFamily(InputFamily::Gamepad);  // a pad glyph until a Context says which
    capture_.setUnbound(!binding);
}

// Its capture, owned by it, goes silently with it (Context::forget).
BindingButton::~BindingButton() = default;

BindingButton& BindingButton::setBinding(std::optional<GamepadButton> b) {
    if (binding_ == b) return *this;
    binding_ = b;
    prompt_->setButton(b);
    capture_.setUnbound(!b);
    return *this;
}

BindingButton& BindingButton::setCapturingText(std::string text) {
    capture_.setText(std::move(text));
    return *this;
}

void BindingButton::stringsChanged() {
    Button::stringsChanged();
    capture_.stringsChanged();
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
    if (capture_.outdated()) requestAfterLayout();
}

void BindingButton::afterLayout() {
    Button::afterLayout();
    capture_.afterLayout();
}

void BindingButton::activate() {
    capture_.start(*prompt_, [this](const CapturedInput& r) { captured.emit(r); });
}

void BindingButton::describeAccessibility(AccessInfo& out) const {
    Button::describeAccessibility(out);
    capture_.describeAccessibility(out, *prompt_, hasAccessibleNameOverride());
}

void BindingButton::internalDescribeInvalid(std::string& out, const std::string& reason) const {
    capture_.describeWith(out, reason, *prompt_, hasAccessibleNameOverride());
}

void BindingButton::internalDescribeApp(std::string& out, const std::string& app) const {
    capture_.describeWith(out, app, *prompt_, hasAccessibleNameOverride());
}

}  // namespace wb
