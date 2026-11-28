#include "core/screens/pause_menu.hpp"

#include "core/screens/prompt_bar.hpp"

namespace game {

namespace {

wb::Button& menuButton(wb::Widget& parent, const char* text) {
    auto& b = parent.add<wb::Button>(text);
    b.setTag("menu-button");
    return b;
}

}  // namespace

PauseMenu::PauseMenu() {
    setTag("pause");
    add<wb::Spacer>().layout().stretch = 1;
    card_ = &add<wb::Panel>();
    card_->setTag("pause-card");
    card_->layout().crossAlign = wb::Align::Center;
    auto& title = card_->add<wb::Label>("Paused");
    title.setTag("title");
    title.layout().crossAlign = wb::Align::Center;
    card_->add<wb::Spacer>(16);
    auto& menu = card_->add<wb::Column>();
    menu.setSpacing(10);
    menu.layout().crossAlign = wb::Align::Center;
    menu.layout().minSize = {280, 0};
    menu.setFocusGroup(wb::FocusGroup{.vertical = wb::FocusWrap::Wrap, .remember = true});
    resume_ = &menuButton(menu, "Resume");
    inventory_ = &menuButton(menu, "Inventory");
    settings_ = &menuButton(menu, "Settings");
    quit_ = &menuButton(menu, "Quit to menu");
    add<wb::Spacer>().layout().stretch = 1;
    addPromptBar(*this);
}

}  // namespace game
