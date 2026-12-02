#include "core/screens/settings_screen.hpp"

#include <array>

#include "core/screens/prompt_bar.hpp"
#include "widgetbox/scale_preset.hpp"

namespace game {

namespace {

constexpr std::array<wb::ScalePreset (*)(), 4> kPresets{&wb::presets::desktop, &wb::presets::tv,
                                                         &wb::presets::handheld, &wb::presets::phone};

wb::Column& page(wb::TabView& tabs, const char* title) {
    auto& col = tabs.addPage<wb::Column>(wb::TabInfo{.text = title});
    col.setSpacing(4).setPadding({16, 12, 16, 12});
    col.setFocusGroup(wb::FocusGroup{.vertical = wb::FocusWrap::Wrap, .remember = true});
    return col;
}

// A Panel.setting-row holding a label and, added by the caller, its control.
wb::Panel& settingRow(wb::Widget& parent, const char* label, wb::Row*& line) {
    auto& row = parent.add<wb::Panel>();
    row.setTag("setting-row");
    line = &row.add<wb::Row>();
    line->setSpacing(16);
    auto& text = line->add<wb::Label>(label);
    text.setTag("setting-label");
    text.layout().minSize = {180, 0};
    return row;
}

wb::Slider& sliderRow(wb::Widget& parent, const char* label, float lo, float hi, float value, float step) {
    wb::Row* line = nullptr;
    settingRow(parent, label, line);
    auto& s = line->add<wb::Slider>(lo, hi, value);
    s.setAccessibleName(label);  // the row's label is a sibling: name the control for screen readers
    s.setStep(step);
    s.layout().stretch = 1;
    s.layout().minSize = {220, 0};
    return s;
}

wb::Checkbox& checkRow(wb::Widget& parent, const char* label, bool value, wb::Panel** rowOut = nullptr) {
    wb::Row* line = nullptr;
    wb::Panel& row = settingRow(parent, label, line);
    if (rowOut) *rowOut = &row;
    auto& box = line->add<wb::Checkbox>("", value);
    box.setAccessibleName(label);
    return box;
}

// A binding row: the action, then the pad button and the key that do it.
void bindingRow(wb::Widget& parent, const char* action, wb::GamepadButton button, wb::Key key) {
    wb::Row* line = nullptr;
    settingRow(parent, action, line);
    line->add<wb::ButtonPrompt>(button).setKey(wb::Shortcut{key});
}

}  // namespace

SettingsScreen::SettingsScreen(wb::Context& ctx, UiSettings& settings) {
    setTag("panel");
    setSpacing(8);
    auto& title = add<wb::Label>("Settings");
    title.setTag("title");
    tabs_ = &add<wb::TabView>();
    tabs_->layout().stretch = 1;
    tabs_->setShoulderSwitching(true);

    auto& video = page(*tabs_, "Video");
    {
        wb::Row* line = nullptr;
        settingRow(video, "Scale preset", line);
        preset_ = &line->add<wb::Dropdown>(std::vector<std::string>{"Desktop", "TV", "Handheld", "Phone"});
        preset_->setSelected(settings.preset);
        preset_->setAccessibleName("Scale preset");
        preset_->onChange([&ctx, &settings](int index) {
            if (index < 0 || index >= static_cast<int>(kPresets.size())) return;
            settings.preset = index;
            // The slider's value stays: Context::userScale() multiplies it by the preset's scale.
            ctx.setScalePreset(kPresets[static_cast<std::size_t>(index)]());
        });
    }
    uiScale_ = &sliderRow(video, "UI scale", 0.5f, 2.f, settings.uiScale, 0.05f);
    uiScale_->onChange([&ctx, &settings](float v) {
        settings.uiScale = v;
        ctx.setUserScale(v);
    });
    fullscreen_ = &checkRow(video, "Fullscreen", settings.fullscreen, &fullscreenRow_);
    fullscreen_->onToggle([this, &settings](bool on) {
        settings.fullscreen = on;
        fullscreenChanged.emit(on);
    });
    fullscreenRow_->setEnabled(false);

    auto& audio = page(*tabs_, "Audio");
    master_ = &sliderRow(audio, "Master volume", 0, 1, settings.master, 0.05f);
    master_->onChange([&settings](float v) { settings.master = v; });
    sliderRow(audio, "Music", 0, 1, settings.music, 0.05f).onChange([&settings](float v) { settings.music = v; });
    sliderRow(audio, "Effects", 0, 1, settings.effects, 0.05f)
        .onChange([&settings](float v) { settings.effects = v; });

    auto& controls = page(*tabs_, "Controls");
    invertY_ = &checkRow(controls, "Invert Y", settings.invertY);
    invertY_->onToggle([&settings](bool on) { settings.invertY = on; });
    bindingRow(controls, "Fire", wb::GamepadButton::RightTrigger, wb::Key::Space);
    bindingRow(controls, "Pause", wb::GamepadButton::Start, wb::Key::Escape);
    bindingRow(controls, "Inventory", wb::GamepadButton::Back, wb::Key::I);
    bindingRow(controls, "Chat", wb::GamepadButton::Y, wb::Key::T);

    addPromptBar(*this, true);
}

}  // namespace game
