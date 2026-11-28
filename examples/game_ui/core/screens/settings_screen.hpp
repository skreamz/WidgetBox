#pragma once

#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/widgets.hpp"

namespace game {

// What the settings screen edits. GameUi owns one, so a closed and reopened screen shows the
// values again.
struct UiSettings {
    int preset = 0;       // 0 desktop, 1 TV, 2 handheld, 3 phone
    float uiScale = 1;    // the slider; Context::userScale() is this times the preset's scale
    float master = 0.8f, music = 0.6f, effects = 0.8f;
    bool fullscreen = false;
    bool invertY = false;
};

// A TabView (Video, Audio, Controls; LB and RB switch). The scale preset and the UI scale apply
// live through the Context, and a preset change keeps the slider's value.
class SettingsScreen : public wb::Panel {
    // No typeName override: the type stays "Panel", so the theme's Panel.<tag> rules style it.
public:
    SettingsScreen(wb::Context& ctx, UiSettings& settings);

    wb::TabView& tabs() { return *tabs_; }
    wb::Dropdown& preset() { return *preset_; }
    wb::Slider& uiScale() { return *uiScale_; }
    wb::Slider& master() { return *master_; }
    wb::Checkbox& fullscreen() { return *fullscreen_; }
    wb::Checkbox& invertY() { return *invertY_; }
    // Fullscreen is the host's to switch, so its row is disabled (and desaturated by the theme)
    // until a host that can do it enables the row and listens to fullscreenChanged.
    void setFullscreenAvailable(bool on) { fullscreenRow_->setEnabled(on); }
    bool fullscreenAvailable() const { return fullscreenRow_->enabled(); }

    wb::Signal<bool> fullscreenChanged;

private:
    wb::TabView* tabs_ = nullptr;
    wb::Dropdown* preset_ = nullptr;
    wb::Slider* uiScale_ = nullptr;
    wb::Slider* master_ = nullptr;
    wb::Checkbox* fullscreen_ = nullptr;
    wb::Checkbox* invertY_ = nullptr;
    wb::Panel* fullscreenRow_ = nullptr;
};

}  // namespace game
