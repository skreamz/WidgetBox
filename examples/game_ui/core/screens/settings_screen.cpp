#include "core/screens/settings_screen.hpp"

#include <algorithm>
#include <array>
#include <string>

#include "core/screens/prompt_bar.hpp"
#include "widgetbox/flow_grid.hpp"
#include "widgetbox/scale_preset.hpp"
#include "widgetbox/scroll_area.hpp"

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

// A Panel.setting-row holding a label and, added to `line` by the caller, its control, which the
// label names for screen readers.
struct SettingRow {
    wb::Panel& panel;
    wb::Row& line;
    wb::Label& label;
};

SettingRow settingRow(wb::Widget& parent, const char* label) {
    auto& row = parent.add<wb::Panel>();
    row.setTag("setting-row");
    auto& line = row.add<wb::Row>();
    line.setSpacing(16);
    auto& text = line.add<wb::Label>(label);
    text.setTag("setting-label");
    text.layout().minSize = {180, 0};
    return {row, line, text};
}

wb::Slider& sliderRow(wb::Widget& parent, const char* label, float lo, float hi, float value, float step) {
    const SettingRow row = settingRow(parent, label);
    auto& s = row.line.add<wb::Slider>(lo, hi, value);
    s.setLabeledBy(&row.label);
    s.setStep(step);
    s.layout().stretch = 1;
    s.layout().minSize = {220, 0};
    return s;
}

// An on/off setting: a Switch (it applies at once).
wb::Switch& switchRow(wb::Widget& parent, const char* label, bool value, wb::Panel** rowOut = nullptr) {
    const SettingRow row = settingRow(parent, label);
    if (rowOut) *rowOut = &row.panel;
    auto& sw = row.line.add<wb::Switch>("");
    sw.setChecked(value);
    sw.setLabeledBy(&row.label);
    return sw;
}

// The Controls page's columns, and the least width of what stands in the second.
constexpr float kControlsColumn = 300, kControlWidth = 112;
// What a row leaves beside it in the scroll area: for a focused button's ring, and for the scroll bar.
constexpr float kFocusRoom = 4, kScrollBarRoom = 12;

// As settingRow, for the Controls page: the control stands beside the label, or below it where the
// two don't fit (a phone). Every row's controls start at one place, so a pad's Down finds the next.
SettingRow controlRow(wb::Widget& parent, const char* label) {
    auto& row = parent.add<wb::Panel>();
    row.setTag("setting-row");
    auto& cells = row.add<wb::FlowGrid>();
    cells.setMinColumnWidth(kControlsColumn).setColumnLimits(1, 2).setSpacing(4);
    cells.layout().margin = {kFocusRoom, 0, kScrollBarRoom, 0};
    auto& text = cells.add<wb::Label>(label);
    text.setTag("setting-label");
    auto& line = cells.add<wb::Row>();
    line.setSpacing(8);
    return {row, line, text};
}

// A capture waits this long, then cancels: a pad's Back is bindable, so it cannot cancel, and a
// phone without a keyboard has no other way out.
constexpr double kCaptureSeconds = 3;

}  // namespace

SettingsScreen::SettingsScreen(wb::Context& ctx, wb::Window& window, UiSettings& settings,
                               std::span<wb::Command* const> bindings, Controls& gameControls)
    : ctx_(ctx), controls_(gameControls), bindings_(bindings.begin(), bindings.end()) {
    setTag("panel");
    setSpacing(8);
    auto& title = add<wb::Label>("Settings");
    title.setTag("title");
    tabs_ = &add<wb::TabView>();
    tabs_->layout().stretch = 1;
    tabs_->setShoulderSwitching(true);

    auto& video = page(*tabs_, "Video");
    {
        const SettingRow row = settingRow(video, "Scale preset");
        preset_ = &row.line.add<wb::Dropdown>(std::vector<std::string>{"Desktop", "TV", "Handheld", "Phone"});
        preset_->setSelected(static_cast<std::size_t>(settings.preset));
        preset_->setLabeledBy(&row.label);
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
    controlsNote_ = &controls.add<wb::Label>("A key does one thing only. Escape always pauses.");
    controlsNote_->setTag("setting-label");
    controlsNote_->setWrap(true);
    controlsNote_->layout().margin = {kFocusRoom, 0, 0, 0};
    auto& rows = controls.add<wb::ScrollArea>();
    rows.setAccessibleName("Keys and buttons");
    rows.setSpacing(4);
    // All the room that is left, and none that the line above needs.
    rows.layout().preferred.h = 0;
    rows.layout().stretch = 1;
    const SettingRow invert = controlRow(rows, "Invert Y");
    invertY_ = &invert.line.add<wb::Switch>("");
    invertY_->setChecked(settings.invertY);
    invertY_->setLabeledBy(&invert.label);
    invertY_->layout().minSize = {kControlWidth, 0};
    invertY_->onToggle([&settings](bool on) { settings.invertY = on; });
    for (std::size_t i = 0; i < kActionCount; ++i) {
        const auto action = static_cast<Action>(i);
        const SettingRow row = controlRow(rows, actionName(action));
        addKeyButton(row.line, action);
        if (i >= bindings_.size()) continue;
        wb::Command* command = bindings_[i];
        auto& button = row.line.add<wb::BindingButton>(command->gamepadButton());
        button.setLabeledBy(&row.label);
        button.layout().minSize = {kControlWidth, 0};
        button.setCaptureOptions({.backCancels = false, .timeoutSeconds = kCaptureSeconds});
        button.setCapturingText("Press a button (wait to cancel)");
        button.captured.connect([this, command](const wb::CapturedInput& r) {
            if (const std::optional<wb::GamepadButton> b = r.button()) rebind(*command, *b);
        });
        bindingConns_.emplace_back(
            command->changed.connect([&button, command] { button.setBinding(command->gamepadButton()); }));
        bindingButtons_.push_back(&button);
    }
    bindingConns_.emplace_back(controls_.changed.connect([this] {
        for (std::size_t i = 0; i < kActionCount; ++i) showBinding(static_cast<Action>(i));
    }));

    addPromptBar(*this, true);
}

void SettingsScreen::addKeyButton(wb::Row& line, Action a) {
    auto& button = line.add<wb::KeyBindingButton>();
    keyButtons_[static_cast<std::size_t>(a)] = &button;
    button.setAccessibleName(std::string(actionName(a)) + " key");  // the pad's button has the action's name
    button.layout().minSize = {kControlWidth, 0};
    button.setPhysical(true);
    wb::InputCaptureOptions o = button.captureOptions();
    o.combinations = false;  // the player holds Shift to sprint and presses E
    // A turn of the wheel has no release, so it can't hold a key's action.
    o.wheel = std::size_t(a) < kActions.size() || a == Action::Jump;
    o.timeoutSeconds = kCaptureSeconds;
    button.setCaptureOptions(o);
    button.captured.connect([this, a](const std::optional<wb::InputBinding>& b) {
        if (b) bindKey(a, *b);
        showBinding(a);
    });
    showBinding(a);
}

// The button shows the action's key, or says that it has none.
void SettingsScreen::showBinding(Action a) {
    const std::optional<wb::InputBinding>& b = controls_.binding(a);
    wb::KeyBindingButton& button = keyButton(a);
    button.setBinding(b);
    button.setText(b ? "" : "No key");
    // What it is bound to is said after its name.
    button.setAccessibleDescription(b ? b->text(ctx_.appleModifiers(), ctx_.strings(), ctx_.platform()) : "No key");
}

void SettingsScreen::bindKey(Action a, const wb::InputBinding& b) {
    const std::optional<Action> loser = controls_.bind(a, b);
    std::string note = std::string(actionName(a)) + ": " +
                       b.text(ctx_.appleModifiers(), ctx_.strings(), ctx_.platform()) + ".";
    if (loser) note += std::string(" ") + actionName(*loser) + " has no key now.";
    controlsNote_->setText(note);
    ctx_.announce(std::move(note));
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
