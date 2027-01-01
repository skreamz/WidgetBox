#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <variant>

#include "widgetbox/detail/binding_capture.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/input_capture.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

class ButtonPrompt;
class PlatformBackend;
class Strings;

/// @addtogroup input
/// @{

/// A key, a mouse button or a way of the wheel that a game's action is bound to, with the modifiers
/// to hold. Unlike a Shortcut it is made to be held: other modifiers don't matter (W still walks
/// while Shift sprints), and its release is found whatever is held then. It is a value that the app
/// matches itself; KeyBinding (command.hpp) is the handle of a shortcut that the Context routes.
///
/// Modifiers::primary in mods says nothing and is ignored everywhere: it is another name for Ctrl or
/// for Cmd, by the platform. A binding is the key that was pressed, so Ctrl+S saved on a PC is still
/// Ctrl+S on a Mac, and Cmd+S saved on a Mac is Super+S on a PC.
struct InputBinding {
    /// What to press. Key::Unknown, the default, is nothing, whatever mods says: it matches no event,
    /// saves and shows as "", and a ButtonPrompt or KeyBindingButton shows it as it does nullopt.
    /// A later 1.x release may add kinds at the end: a std::visit over it needs a branch for the rest.
    std::variant<Key, MouseButton, WheelDirection> input = Key::Unknown;
    Modifiers mods{};  ///< the modifiers to hold for the press
    /// input's Key is a place (KeyEvent::position), named as on a US keyboard: W is the key above S
    /// on every keyboard. It says nothing for the mouse. A host may not tell the place of a key
    /// (KeyEvent::position is Unknown): then its KeyEvent::key is taken for the place, as it would be
    /// on a US keyboard.
    bool physical = false;

    /// Whether e is the press or the release of this key or mouse button, or the wheel turning this
    /// way. The caller reads from e which it is.
    /// - A press needs every modifier of mods, and minds no other. A release never looks at them, so
    ///   nothing stays pressed when Shift is let go first. When the key pressed is a modifier itself,
    ///   its own flag in mods, here or in e, doesn't matter.
    /// - A key's repeats are no press. A mouse's PointerAction::Cancel lets every button go, so it
    ///   matches as a release. Touch and pen match nothing.
    /// - Every ScrollEvent that turns mostly this way matches, however small its delta: one for each
    ///   notch of a wheel with notches, several for the same turn of a smooth wheel or a touchpad. For
    ///   one step a notch, add up the deltas and step at each whole 1. A turn has no release. The
    ///   Context tells its modifiers (ScrollEvent::mods).
    bool matches(const Event& e) const;

    /// The text to show: "Ctrl+S", "Right Click", "Wheel Up", on Apple (Context::appleModifiers())
    /// with the symbols of its modifiers, and the names from strings, as Shortcut::text. A place shows
    /// what the user's keyboard prints there: platform's keyLabel, else the name of its keyAt; without
    /// a platform (Context::platform()), the key of a US keyboard. A modifier key shows without its own
    /// flag in mods (Shift+LeftShift is "Left Shift"). "" when nothing is bound.
    std::string text(bool apple, const Strings& strings, PlatformBackend* platform = nullptr) const;

    /// The binding as text for a settings file: "Ctrl+S", "Mouse Secondary", "Wheel Up", and "\@W" for
    /// a place. Always in English, and the same on every platform and keyboard; later versions read
    /// it. The modifiers come first, as Ctrl, Alt, Shift and Super. The keys have the names Shortcut
    /// lists first, so those of the punctuation keys are the characters themselves (Ctrl+;) and the
    /// keypad's are words (KeypadAdd): a '+' always follows a modifier. A modifier key that is no place
    /// is saved without its own flag in mods. "" when nothing is bound.
    std::string save() const;
    /// Reads what save() wrote, ignoring case and with the modifiers in any order. nullopt for anything
    /// else: an unknown name, a modifier given twice, other names of a key that Shortcut reads (Esc,
    /// Primary), or a space too many.
    static std::optional<InputBinding> parse(std::string_view saved);

    /// The binding for what a capture took: by its key or, with physical, by its place (its key, where
    /// the host told no place). A key without a Key (the O with two dots of a German keyboard) is
    /// always bound by its place. nullopt when it was cancelled, and for a pad's button, trigger or
    /// stick.
    static std::optional<InputBinding> from(const CapturedInput& c, bool physical = false);

    /// Equal when they match the same input on every keyboard. Modifiers::primary is not compared, nor
    /// is physical for the mouse, nor a modifier key's own flag in mods: Shift+LeftShift is LeftShift.
    /// For a modifier key's place that flag counts, as another key may be there (Ctrl and Alt
    /// swapped). Two bindings of nothing are equal.
    friend bool operator==(const InputBinding& a, const InputBinding& b);
};

/// @}

/// @addtogroup game
/// @{

/// A button for a remapping screen, BindingButton's partner for the keyboard and the mouse: it shows
/// an InputBinding as a ButtonPrompt (its child) and captures a new one when activated. typeName
/// "KeyBindingButton", Role::Button.
///
/// - The prompt shows binding() in every input family. Without one the button reads "Not set"
///   (binding.none).
/// - Activation (a click, Enter, Space, gamepad A) starts Context::captureNextInput with
///   captureOptions(); while capturing the prompt hides and the text reads capturingText(). The click
///   that started it is not taken. Activating it again while it captures does nothing.
/// - The result is emitted by `captured`, nullopt when it was cancelled: by default with Escape, or
///   Back on a pad. The binding is not changed: the app applies it (setBinding) or rejects it.
/// - The other buttons of a pad and its triggers are swallowed meanwhile, and the capture goes on.
/// - Destroying it (removing it, destroying its window) while it captures cancels the capture
///   silently: `captured` is not emitted.
/// - A capture is cancelled, and `captured` emitted, once the button can't be reached: hidden or
///   disabled, itself or what it is in (another tab, a pushed screen), or under a modal that it is not
///   inside. The input that comes next goes to what is there. The button announces nothing then.
///   Scrolled out of view or without the focus, it goes on capturing.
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
class KeyBindingButton : public Button {
public:
    /// Shows binding ("Not set" for nullopt).
    explicit KeyBindingButton(std::optional<InputBinding> binding = std::nullopt);
    ~KeyBindingButton() override;

    /// The binding shown. Setting the same place again asks the platform again what is printed there,
    /// for after a change of the keyboard's layout (ButtonPrompt::setBinding).
    ///@{
    KeyBindingButton& setBinding(std::optional<InputBinding> b);
    const std::optional<InputBinding>& binding() const { return binding_; }
    ///@}
    /// What a capture takes. By default keys, modifier keys alone, combinations, the mouse's buttons
    /// and the wheel, and Escape cancels.
    /// - A change while it captures applies to the next capture.
    /// - A pad binds nothing here. `triggers` changes nothing: a trigger is swallowed either way.
    /// - With `sticks` a stick is swallowed too, and the capture goes on. Without, the default, it moves
    ///   the focus as usual meanwhile (as with BindingButton), and the capture goes on also when the
    ///   focus left the button.
    ///@{
    KeyBindingButton& setCaptureOptions(const InputCaptureOptions& o) {
        capture_.options = o;
        return *this;
    }
    const InputCaptureOptions& captureOptions() const { return capture_.options; }
    ///@}
    /// Captured keys are bound by their place (InputBinding::physical), as suits WASD: the same keys on
    /// a French keyboard, shown as ZQSD. Off by default: by what is printed on them.
    ///@{
    KeyBindingButton& setPhysical(bool on) {
        physical_ = on;
        return *this;
    }
    bool physical() const { return physical_; }
    ///@}
    /// The text shown while capturing; a change shows at once when it is capturing. Until it is set it
    /// is the library's own, from Context::strings, and follows a change of them.
    ///@{
    KeyBindingButton& setCapturingText(std::string text);
    const std::string& capturingText() const { return capture_.text(); }
    ///@}
    /// Whether a capture it started is running.
    bool capturing() const { return capture_.running(); }
    /// The prompt child that shows the binding.
    const ButtonPrompt& prompt() const { return *prompt_; }

    /// Each capture's result; nullopt when it was cancelled or timed out.
    Signal<std::optional<InputBinding>> captured;

    void arrange(Rect r) override;
    std::string_view typeName() const override { return "KeyBindingButton"; }

protected:
    void activate() override;
    void describeAccessibility(AccessInfo& out) const override;
    void stringsChanged() override;
    void afterLayout() override;

private:
    /// @cond WB_INTERNAL
    void internalDescribeInvalid(std::string& out, const std::string& reason) const override;
    void internalDescribeApp(std::string& out, const std::string& app) const override;
    /// @endcond
    bool unbound() const;

    ButtonPrompt* prompt_ = nullptr;
    std::optional<InputBinding> binding_;
    detail::BindingCapture capture_;
    bool physical_ = false;
};

/// @}

}  // namespace wb
