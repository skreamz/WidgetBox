#pragma once

#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"

namespace game {

// Resume, Inventory, Settings and Quit to menu on a smaller centred card (Panel.pause-card), over a
// full-window translucent scrim (this panel, Panel.pause) that carries the backdrop blur: the
// blurred scene, and the HUD that GameUi keeps painted and frozen under this translucent screen
// (ScreenOptions{.coversBelow = false, .pauseBelow = true}), show around the card and through it.
// GameUi connects the buttons.
class PauseMenu : public wb::Panel {
    // No typeName override: the type stays "Panel", so the theme's Panel.<tag> rules style it.
public:
    PauseMenu();

    wb::Button& resume() { return *resume_; }
    wb::Button& inventory() { return *inventory_; }
    wb::Button& settings() { return *settings_; }
    wb::Button& quitToMenu() { return *quit_; }
    // The centred card holding the title and the buttons.
    wb::Panel& card() { return *card_; }

private:
    wb::Button* resume_ = nullptr;
    wb::Button* inventory_ = nullptr;
    wb::Button* settings_ = nullptr;
    wb::Button* quit_ = nullptr;
    wb::Panel* card_ = nullptr;
};

}  // namespace game
