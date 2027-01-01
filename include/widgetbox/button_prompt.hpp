#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "widgetbox/command.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/input_binding.hpp"
#include "widgetbox/shortcut.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

class Strings;

/// @addtogroup game
/// @{

/// The icon of a gamepad button (or a keyboard key) in the input family in use, with an optional
/// label after it ("Confirm"). typeName "ButtonPrompt", Role::Image; its label is its accessible
/// name (accessibleName() falls back to the shown control's display text).
///
/// What it shows follows shownFamily(): the pinned family (setFamily), else Context::inputFamily(),
/// live (a family switch relayouts only this prompt's ancestors, and only when its size changes).
/// - Xbox, PlayStation, Nintendo, Gamepad: the theme's icon for (family, button)
///   (Theme::promptIcon, from the theme in scope: Widget::setTheme, then the Context's), else a
///   built-in vector glyph: a circle or pill in palette.surfaceRaised with a palette.border rim
///   and palette.text content (text in the widget's font, shapes drawn by the Painter). Nothing
///   without a button.
/// - KeyboardMouse: the theme's icon for the key, else a keycap (a rounded rect with the
///   shortcut's display text, its names from Context::strings). Nothing without a key.
/// - Touch: the theme's icon for (Touch, button), else nothing.
/// A built-in glyph's word ("Menu", "Options") and the spoken names are from Context::strings too.
/// Theme icons are stretched over a square and tinted by the style's markTint (they are marks).
///
/// The names are positions: A is the south button in every family (a PlayStation prompt for A
/// draws the cross, a Nintendo one the letter B), and the built-in activate and back stay on the
/// south and east buttons.
///
/// The icon is 1.5 times the resolved font size tall; the label follows after controlPadX / 2.
/// A prompt with nothing to show measures 0 x 0 and paints nothing, its label included.
class ButtonPrompt : public Widget {
public:
    explicit ButtonPrompt(GamepadButton button, std::string label = {});
    /// A key's prompt: no button, and the family pinned to KeyboardMouse, so it shows the key's
    /// icon or keycap in every input family (a key list beside pad bindings). setFamily(nullopt)
    /// makes it follow the family again, showing nothing in a pad or touch family.
    explicit ButtonPrompt(Shortcut key, std::string label = {});
    /// An input binding's prompt: a key, a mouse button or the wheel, in every input family as the
    /// Shortcut's. It shows InputBinding::text on a keycap, or the theme's icon for a key without
    /// modifiers (the printed key's, for a place).
    explicit ButtonPrompt(InputBinding binding, std::string label = {});
    /// Shows the command's gamepadButton(), shortcut() and plainLabel(), and follows its changes.
    /// Once the command is removed the prompt is blank.
    explicit ButtonPrompt(Command& command);
    ~ButtonPrompt() override;

    /// The button shown for the gamepad and touch families, the key or the input binding shown for
    /// KeyboardMouse (setting one of these two clears the other), and the label after the icon. On a
    /// prompt made from a Command, the command's next change replaces them all.
    ///@{
    ButtonPrompt& setButton(std::optional<GamepadButton> b);
    ButtonPrompt& setKey(std::optional<Shortcut> k);
    /// A binding by place shows what the keyboard printed there when it was set. The library is not
    /// told when the user changes the keyboard's layout: set the binding again to show the new one.
    ButtonPrompt& setBinding(std::optional<InputBinding> b);
    ButtonPrompt& setLabel(std::string text);
    const std::optional<GamepadButton>& button() const { return button_; }
    const std::optional<Shortcut>& key() const { return key_; }
    const std::optional<InputBinding>& binding() const { return binding_; }
    ///@}

    /// Pins a family; unset, the prompt follows Context::inputFamily().
    ButtonPrompt& setFamily(std::optional<InputFamily> f);
    InputFamily shownFamily() const;

    /// The label, else the display text of what is shown ("A", "Cross", "Ctrl+S"); empty when
    /// nothing is shown.
    std::string accessibleName() const;

    Size measure(Size available) override;
    std::string_view typeName() const override { return "ButtonPrompt"; }
    Role role() const override { return Role::Image; }

protected:
    /// AccessRole Image, named by accessibleName(); with nothing shown (no name) it is not a node.
    void describeAccessibility(AccessInfo& out) const override;
    void paintContent(Painter& p) override;
    void windowChanged(Window* old) override;

private:
    struct Shown;
    Shown resolve() const;
    Size naturalSize(float* iconWidth = nullptr) const;
    void accessibleNameInto(std::string& out) const;  ///< accessibleName, keeping out's capacity
    void refreshKeyText() const;  ///< keyText_ for key_ or binding_ (one is set)
    void refresh();
    void followFamily();
    void syncFromCommand();
    void commandRemoved();

    std::optional<GamepadButton> button_;
    std::optional<Shortcut> key_;
    std::optional<InputBinding> binding_;  ///< never with key_
    std::optional<InputFamily> family_;
    Command* command_ = nullptr;
    const Context* followed_ = nullptr;  ///< the Context familyConn_ listens to
    ScopedConnection familyConn_, changedConn_, removedConn_;
    Size lastSize_{};      ///< what the latest measure returned
    float iconW_ = 0;      ///< the icon's width in that measure
    mutable std::string keyText_;  ///< the keycap's text
    mutable Key iconKey_ = Key::Unknown;  ///< binding_'s key that a theme's icon may stand for
    mutable int keyTextApple_ = -1;  ///< the modifiers' style keyText_ was built with; -1: build it
    mutable const PlatformBackend* keyTextPlatform_ = nullptr;  ///< and the platform, for a place
    mutable std::shared_ptr<const Strings> keyTextFrom_;  ///< and the texts it was built with
};

/// @}

}  // namespace wb
