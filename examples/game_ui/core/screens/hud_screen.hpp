#pragma once

#include "widgetbox/widget.hpp"

namespace game {

// The in-game screen. Task 8 fills it (bars, minimap, anchors, terminal); for now it is empty.
class HudScreen : public wb::Widget {
public:
    HudScreen() = default;
    std::string_view typeName() const override { return "HudScreen"; }
};

}  // namespace game
