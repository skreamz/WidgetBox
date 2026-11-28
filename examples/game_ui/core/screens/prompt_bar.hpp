#pragma once

#include "widgetbox/button_prompt.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"

namespace game {

// The row of button prompts along the bottom of a menu screen: A Select, B Back, and with `tabs`
// LB / RB Tabs. Styled by the theme's Row.prompt-bar rule.
inline wb::Row& addPromptBar(wb::Widget& parent, bool tabs = false) {
    auto& bar = parent.add<wb::Row>();
    bar.setTag("prompt-bar");
    bar.setSpacing(24);
    bar.add<wb::ButtonPrompt>(wb::GamepadButton::A, "Select").setKey(wb::Shortcut{wb::Key::Enter});
    bar.add<wb::ButtonPrompt>(wb::GamepadButton::B, "Back").setKey(wb::Shortcut{wb::Key::Escape});
    if (tabs) {
        auto& pair = bar.add<wb::Row>();
        pair.setSpacing(4);
        pair.add<wb::ButtonPrompt>(wb::GamepadButton::LeftShoulder).setKey(wb::Shortcut{wb::Key::PageUp});
        pair.add<wb::ButtonPrompt>(wb::GamepadButton::RightShoulder, "Tabs").setKey(wb::Shortcut{wb::Key::PageDown});
    }
    return bar;
}

}  // namespace game
