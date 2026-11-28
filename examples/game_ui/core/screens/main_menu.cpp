#include "core/screens/main_menu.hpp"

#include "core/screens/prompt_bar.hpp"

namespace game {

namespace {

wb::Button& menuButton(wb::Widget& parent, const char* text) {
    auto& b = parent.add<wb::Button>(text);
    b.setTag("menu-button");
    return b;
}

}  // namespace

MainMenu::MainMenu() {
    setPadding({24, 24, 24, 24});
    add<wb::Spacer>().layout().stretch = 1;
    auto& title = add<wb::Label>("WIDGETBOX ARENA");
    title.setTag("title");
    title.layout().crossAlign = wb::Align::Center;
    add<wb::Spacer>(24);

    auto& menu = add<wb::Column>();
    menu.setTag("menu");
    menu.setSpacing(10);
    menu.layout().crossAlign = wb::Align::Center;
    menu.layout().minSize = {300, 0};
    menu.setFocusGroup(wb::FocusGroup{.vertical = wb::FocusWrap::Wrap, .remember = true});
    auto& playRow = menu.add<wb::Row>();
    playRow.setSpacing(10);
    play_ = &menuButton(playRow, "Play");
    play_->layout().stretch = 1;
    auto& coin = playRow.add<wb::Panel>();
    coin.setTag("coin");
    coin.layout().minSize = {32, 32};
    coin.layout().crossAlign = wb::Align::Center;
    lobby_ = &menuButton(menu, "Lobby");
    settings_ = &menuButton(menu, "Settings");
    quit_ = &menuButton(menu, "Quit");

    add<wb::Spacer>().layout().stretch = 1;
    addPromptBar(*this);
}

}  // namespace game
