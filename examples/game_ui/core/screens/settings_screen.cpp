#include "core/screens/settings_screen.hpp"

#include <algorithm>
#include <array>
#include <string>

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

// An on/off setting: a Switch (it applies at once).
wb::Switch& switchRow(wb::Widget& parent, const char* label, bool value, wb::Panel** rowOut = nullptr) {
    wb::Row* line = nullptr;
    wb::Panel& row = settingRow(parent, label, line);
    if (rowOut) *rowOut = &row;
    auto& sw = line->add<wb::Switch>("");
    sw.setChecked(value);
    sw.setAccessibleName(label);
    return sw;
}

// A capture waits this long, then cancels: Back is bindable, so it cannot cancel.
constexpr double kCaptureSeconds = 3;

}  // namespace

SettingsScreen::SettingsScreen(wb::Context& ctx, wb::Window& window, UiSettings& settings,
                               std::span<wb::Command* const> bindings)
    : bindings_(bindings.begin(), bindings.end()) {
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
        preset_->setSelected(static_cast<std::size_t>(settings.preset));
        preset_->setAccessibleName("Scale preset");
        preset_->onChange([&ctx, &settings](std::size_t index) {
            if (index >= kPresets.size()) return;
            settings.preset = static_cast<int>(index);
            // The slider's value stays: Context::userScale() multiplies it by the preset's scale.
            ctx.setScalePreset(kPresets[index]());
        });
    }
    uiScale_ = &sliderRow(video, "UI scale", 0.5f, 2.f, settings.uiScale, 0.05f);
    uiScale_->onChange([&ctx, &settings](float v) {
        settings.uiScale = v;
        ctx.setUserScale(v);
    });
    // What the window is, not what was asked: the system may refuse, or the user may leave
    // fullscreen with the window's own controls.
    settings.fullscreen = window.isFullscreen();
    fullscreen_ = &switchRow(video, "Fullscreen", settings.fullscreen, &fullscreenRow_);
    fullscreen_->onToggle([this, &window, &settings](bool on) {
        if (window.setFullscreen(on)) return;
        // Refused: the box shows the window again (a request taken but ignored can't be seen).
        settings.fullscreen = window.isFullscreen();
        fullscreen_->setChecked(settings.fullscreen);
    });
    stateConn_ = window.stateChanged.connect([this, &settings](wb::WindowState s) {
        settings.fullscreen = s == wb::WindowState::Fullscreen;
        fullscreen_->setChecked(settings.fullscreen);  // emits no toggled: nothing is asked again
    });
    const wb::PlatformBackend* platform = ctx.platform();
    fullscreenRow_->setEnabled(platform && platform->capabilities().windowStates);

    auto& audio = page(*tabs_, "Audio");
    master_ = &sliderRow(audio, "Master volume", 0, 1, settings.master, 0.05f);
    master_->onChange([&settings](float v) { settings.master = v; });
    sliderRow(audio, "Music", 0, 1, settings.music, 0.05f).onChange([&settings](float v) { settings.music = v; });
    sliderRow(audio, "Effects", 0, 1, settings.effects, 0.05f)
        .onChange([&settings](float v) { settings.effects = v; });

    auto& controls = page(*tabs_, "Controls");
    invertY_ = &switchRow(controls, "Invert Y", settings.invertY);
    invertY_->onToggle([&settings](bool on) { settings.invertY = on; });
    // A row per command: the BindingButton rebinds its pad button; the key is shown, not edited.
    for (wb::Command* command : bindings_) {
        const std::string label = command->plainLabel();
        wb::Row* line = nullptr;
        settingRow(controls, label.c_str(), line);
        auto& button = line->add<wb::BindingButton>(command->gamepadButton());
        button.setAccessibleName(label);
        button.layout().minSize = {140, 0};
        button.setCaptureOptions({.backCancels = false, .timeoutSeconds = kCaptureSeconds});
        button.setCapturingText("Press a button (wait to cancel)");
        button.captured.connect([this, command](const wb::CapturedInput& r) {
            if (const std::optional<wb::GamepadButton> b = r.button()) rebind(*command, *b);
        });
        bindingConns_.emplace_back(
            command->changed.connect([&button, command] { button.setBinding(command->gamepadButton()); }));
        bindingButtons_.push_back(&button);
        if (command->shortcut()) {
            line->add<wb::ButtonPrompt>(*command->shortcut());
        } else {
            line->add<wb::Label>("Left click");  // fire's key is the mouse button (HudScreen)
        }
    }

    addPromptBar(*this, true);
}

void SettingsScreen::rebind(wb::Command& command, wb::GamepadButton b) {
    if (std::find(bindings_.begin(), bindings_.end(), &command) == bindings_.end()) return;
    const std::optional<wb::GamepadButton> old = command.gamepadButton();
    if (old == b) return;
    for (wb::Command* other : bindings_)
        if (other != &command && other->gamepadButton() == b) other->setGamepadButton(old);
    command.setGamepadButton(b);
}

}  // namespace game
