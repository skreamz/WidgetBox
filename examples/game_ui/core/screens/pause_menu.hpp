#pragma once

#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"

namespace game {

// Resume, Inventory, Settings and Quit to menu, centred on a full-screen panel that blurs the
// scene behind it (the theme's Panel.pause). GameUi connects the buttons.
class PauseMenu : public wb::Panel {
    // No typeName override: the type stays "Panel", so the theme's Panel.<tag> rules style it.
public:
    PauseMenu();

    wb::Button& resume() { return *resume_; }
    wb::Button& inventory() { return *inventory_; }
    wb::Button& settings() { return *settings_; }
    wb::Button& quitToMenu() { return *quit_; }

private:
    wb::Button* resume_ = nullptr;
    wb::Button* inventory_ = nullptr;
    wb::Button* settings_ = nullptr;
    wb::Button* quit_ = nullptr;
};

}  // namespace game
