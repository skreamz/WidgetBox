#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "widgetbox/button_prompt.hpp"
#include "widgetbox/detail/binding_capture.hpp"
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
///   the generic Gamepad glyphs. Without a binding the button reads "Not set" (binding.none).
/// - Activation (a click, Enter, Space, gamepad A) starts Context::captureNextInput with
///   captureOptions(); while capturing the prompt hides and the text reads capturingText()
///   (default "Press a button...", with an ellipsis character).
///   Activating it again while it captures does nothing.
/// - What it says: the binding, or "Not set" without one. That is its accessible name, unless the app
///   named it (setLabel, setAccessibleName, setLabeledBy): then it is its description, and the tooltip,
///   the invalid reason or the app's own description (setAccessibleDescription) follows: "W. Hold to
///   run". While it captures, its description is capturingText() in place of the binding, also where
///   the app didn't name it; its name stays.
/// - Announced once each (Context::announce): capturingText() as a capture starts, and what it is bound
///   to after `captured` was emitted, cancelled or not. Call setBinding in the handler, then the new
///   binding is announced. If the handler announces something itself, that stands in its place.
///   A button that the handler removes, with its row or its window too, says nothing: an app that
///   builds its rows again in the handler announces the result itself.
/// - Name the button after what it binds ("Fire"). Without a name of the app's a new binding is also a
///   new accessible name, which some screen readers say by themselves, beside the announcement.
/// - Button::setText puts a text of the app's beside the prompt, and in place of "Not set". It is said
///   too, before the binding ("Fire. W"), unless it is also the button's name. It makes room for
///   capturingText() during a capture and is back before `captured` is emitted.
/// - The result, cancelled or not, is emitted by `captured`. The binding is not changed: the
///   app applies it (setBinding, and e.g. Command::setGamepadButton) or rejects it.
/// - Destroying it (removing it, destroying its window) while it captures cancels the capture
///   silently: `captured` is not emitted.
/// - A capture is cancelled, and `captured` emitted, once the button can't be reached: hidden or
///   disabled, itself or what it is in (another tab, a pushed screen), or under a modal that it is not
///   inside. The input that comes next goes to what is there. The button announces nothing then.
///   Scrolled out of view or without the focus, it goes on capturing.
class BindingButton : public Button {
public:
    /// Shows binding ("Not set" for nullopt).
    explicit BindingButton(std::optional<GamepadButton> binding);
    ~BindingButton() override;

    /// The binding shown.
    ///@{
    BindingButton& setBinding(std::optional<GamepadButton> b);
    const std::optional<GamepadButton>& binding() const { return binding_; }
    ///@}
    /// What a capture takes (default InputCaptureOptions{}: buttons and triggers). A change while it
    /// captures applies to the next capture. Without InputCaptureOptions::sticks a stick moves the
    /// focus as usual meanwhile, and the capture goes on.
    ///@{
    BindingButton& setCaptureOptions(const InputCaptureOptions& o) {
        capture_.options = o;
        return *this;
    }
    const InputCaptureOptions& captureOptions() const { return capture_.options; }
    ///@}
    /// The text shown while capturing; a change shows at once when it is capturing. Say how to
    /// cancel when captureOptions() changes it (backCancels off, a timeout). Until it is set it is
    /// the library's own, from Context::strings, and follows a change of them.
    ///@{
    BindingButton& setCapturingText(std::string text);
    const std::string& capturingText() const { return capture_.text(); }
    ///@}
    /// Whether a capture it started is running.
    bool capturing() const { return capture_.running(); }
    /// The prompt child that shows the binding.
    const ButtonPrompt& prompt() const { return *prompt_; }

    /// Each capture's result (CapturedInput::cancelled() for a cancel or timeout).
    Signal<CapturedInput> captured;

    Size measure(Size available) override;
    void arrange(Rect r) override;
    std::string_view typeName() const override { return "BindingButton"; }

protected:
    void activate() override;
    void describeAccessibility(AccessInfo& out) const override;
    void windowChanged(Window* old) override;
    void afterLayout() override;
    void stringsChanged() override;

private:
    /// @cond WB_INTERNAL
    void internalDescribeInvalid(std::string& out, const std::string& reason) const override;
    void internalDescribeApp(std::string& out, const std::string& app) const override;
    /// @endcond
    void followFamily();
    void refreshFamily();

    ButtonPrompt* prompt_ = nullptr;
    std::optional<GamepadButton> binding_;
    detail::BindingCapture capture_;
    const Context* followed_ = nullptr;       ///< the Context familyConn_ listens to
    ScopedConnection familyConn_, activeConn_;
};

/// @}

}  // namespace wb
