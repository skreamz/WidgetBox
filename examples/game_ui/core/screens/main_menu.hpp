#pragma once

#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"

namespace game {

// The title, Play (with the coin flipbook beside it), Lobby, Settings and Quit, and a prompt bar.
// GameUi connects the four buttons.
class MainMenu : public wb::Column {
public:
    MainMenu();

    wb::Button& play() { return *play_; }
    wb::Button& lobby() { return *lobby_; }
    wb::Button& settings() { return *settings_; }
    wb::Button& quit() { return *quit_; }
    std::string_view typeName() const override { return "MainMenu"; }

private:
    wb::Button* play_ = nullptr;
    wb::Button* lobby_ = nullptr;
    wb::Button* settings_ = nullptr;
    wb::Button* quit_ = nullptr;
};

}  // namespace game
