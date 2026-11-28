#pragma once

#include <string>

#include "widgetbox/widgets.hpp"

namespace game {

// "Joining <server>" over a ProgressBar. GameUi drives the bar from game time.
class LoadingScreen : public wb::Panel {
    // No typeName override: the type stays "Panel", so the theme's Panel.<tag> rules style it.
public:
    LoadingScreen();

    void setSubject(const std::string& text);
    void setProgress(float fraction);
    float progress() const { return bar_->value(); }

private:
    wb::Label* subject_ = nullptr;
    wb::ProgressBar* bar_ = nullptr;
};

}  // namespace game
