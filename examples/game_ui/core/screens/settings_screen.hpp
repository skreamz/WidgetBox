#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

#include "widgetbox/binding_button.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/widgets.hpp"

namespace game {

// What the settings screen edits. GameUi owns one, so a closed and reopened screen shows the
// values again. The pad bindings are not here: they live in GameUi's commands, which outlive the
// screen. The game saves nothing to disk, so every setting lasts as long as the GameUi.
struct UiSettings {
    int preset = 0;       // 0 desktop, 1 TV, 2 handheld, 3 phone
    float uiScale = 1;    // the slider; Context::userScale() is this times the preset's scale
    float master = 0.8f, music = 0.6f, effects = 0.8f;
    bool fullscreen = false;
    bool invertY = false;
};

// A TabView (Video, Audio, Controls; LB and RB switch). The scale preset and the UI scale apply
// live through the Context, and a preset change keeps the slider's value.
//
// The Controls page has a row per command in `bindings`: its label, a BindingButton showing its
// pad button and its key (fixed). Activating the BindingButton captures the next pad button or
// trigger, Back included (Escape or 3 s with no press cancels), which becomes the command's button
// (Command::setGamepadButton); a button another of the commands had moves to it from this one
// (the two swap). Each BindingButton follows its command's button.
class SettingsScreen : public wb::Panel {
    // No typeName override: the type stays "Panel", so the theme's Panel.<tag> rules style it.
public:
    SettingsScreen(wb::Context& ctx, wb::Window& window, UiSettings& settings, std::span<wb::Command* const> bindings);

    wb::TabView& tabs() { return *tabs_; }
    wb::Dropdown& preset() { return *preset_; }
    wb::Slider& uiScale() { return *uiScale_; }
    wb::Slider& master() { return *master_; }
    wb::Checkbox& fullscreen() { return *fullscreen_; }
    wb::Checkbox& invertY() { return *invertY_; }
    // The Controls page's BindingButtons, in the order of the commands given.
    std::span<wb::BindingButton* const> bindingButtons() const { return bindingButtons_; }
    // Gives the command `b` (a captured button). The command that had `b` takes the command's
    // old button. Nothing changes when the command already has it or is not one of the screen's.
    void rebind(wb::Command& command, wb::GamepadButton b);
    // The Fullscreen row switches the window (Window::setFullscreen) and follows its state, also
    // when the system changes it. It is disabled (and desaturated by the theme) where the window's
    // platform offers no window states (PlatformCapabilities::windowStates): a headless host.
    bool fullscreenAvailable() const { return fullscreenRow_->enabled(); }

private:
    wb::TabView* tabs_ = nullptr;
    wb::Dropdown* preset_ = nullptr;
    wb::Slider* uiScale_ = nullptr;
    wb::Slider* master_ = nullptr;
    wb::Checkbox* fullscreen_ = nullptr;
    wb::Checkbox* invertY_ = nullptr;
    wb::Panel* fullscreenRow_ = nullptr;
    std::vector<wb::Command*> bindings_;
    std::vector<wb::BindingButton*> bindingButtons_;
    std::vector<wb::ScopedConnection> bindingConns_;
    wb::ScopedConnection stateConn_;
};

}  // namespace game
