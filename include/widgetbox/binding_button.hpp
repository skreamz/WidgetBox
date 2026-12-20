#pragma once

#include <memory>
#include <optional>
#include <string_view>

#include "widgetbox/button_prompt.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/input_capture.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

/// @addtogroup game
/// @{

/// A button for a remapping screen: it shows a gamepad binding as a ButtonPrompt (its child) and
/// captures a new one when activated. typeName "BindingButton", Role::Button.
///
/// - The prompt shows binding() in Context::inputFamily() while that is a pad family; under
///   KeyboardMouse and Touch it shows the active pad's family (Context::activeGamepad), else
///   the generic Gamepad glyphs. Nothing shows without a binding.
/// - Activation (a click, Enter, Space, gamepad A) starts Context::captureNextInput with
///   captureOptions(); while capturing the prompt hides and the text reads "Press a button...".
///   Activating it again while it captures does nothing.
/// - The result, cancelled or not, is emitted by `captured`. The binding is not changed: the
///   app applies it (setBinding, and e.g. Command::setGamepadButton) or rejects it.
/// - Destroying it (removing it, destroying its window) while it captures cancels the capture
///   silently: `captured` is not emitted.
class BindingButton : public Button {
public:
    /// Shows binding (nothing for nullopt).
    explicit BindingButton(std::optional<GamepadButton> binding);
    ~BindingButton() override;

    /// The binding shown.
    ///@{
    BindingButton& setBinding(std::optional<GamepadButton> b);
    const std::optional<GamepadButton>& binding() const { return binding_; }
    ///@}
    /// What a capture takes (default InputCaptureOptions{}: buttons and triggers).
    ///@{
    BindingButton& setCaptureOptions(const InputCaptureOptions& o) {
        options_ = o;
        return *this;
    }
    const InputCaptureOptions& captureOptions() const { return options_; }
    ///@}
    /// Whether a capture it started is running.
    bool capturing() const { return capturing_; }
    /// The prompt child that shows the binding.
    const ButtonPrompt& prompt() const { return *prompt_; }

    /// Each capture's result (CapturedInput::cancelled() for a cancel or timeout).
    Signal<CapturedInput> captured;

    Size measure(Size available) override;
    void arrange(Rect r) override;
    std::string_view typeName() const override { return "BindingButton"; }

protected:
    void activate() override;
    /// Named by label(), else the prompt's accessible name, else text().
    void describeAccessibility(AccessInfo& out) const override;
    void windowChanged(Window* old) override;

private:
    void followFamily();
    void refreshFamily();
    void finish(const CapturedInput& r);

    ButtonPrompt* prompt_ = nullptr;
    std::optional<GamepadButton> binding_;
    InputCaptureOptions options_;
    bool capturing_ = false;
    Context* captureCtx_ = nullptr;           ///< the Context running its capture
    const Context* followed_ = nullptr;       ///< the Context familyConn_ listens to
    ScopedConnection familyConn_, activeConn_;
    std::shared_ptr<char> alive_ = std::make_shared<char>();  ///< the capture callback's guard
};

/// @}

}  // namespace wb
