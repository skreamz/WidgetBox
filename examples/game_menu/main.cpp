// Game menu (Layer 3e): a console-style front end driven by a gamepad, the keyboard or touch.
// - A ScreenStack with Slide transitions holds the main menu, the settings and a touch demo.
//   B (or Escape, or Android's back) pops; focus returns to where it was (focus groups remember).
// - The settings are a TabView whose pages LB and RB switch (setShoulderSwitching), with a
//   scale preset picker (Desktop, TV, Handheld, Phone: Context::setScalePreset).
// - A prompt bar along the bottom ("A Select", "B Back", "LB/RB Tabs") follows the input family
//   in use: Xbox, PlayStation and Nintendo glyphs, a generic pad, or keycaps.
// - A TouchControls layer over everything (a virtual stick and two buttons) shows while the
//   family is Touch. The stick drives the virtual pad's left stick, so it moves focus like a real
//   one; the buttons press A and B.
//
// By default it runs through wb::App with SDL's renderer. --vulkan makes the same App draw with
// wb::vulkan (AppOptions::renderer = wb::vulkan::appRenderer()).
//
// Flags: --vulkan; --frames <n> (default 120) and --exit, which quits after n frames and then
// drives the menu headlessly and checks it (the smoke tests run "--frames 120 --exit" under the
// offscreen video driver): D-pad down moves focus, A pushes the settings, RB and LB switch tabs, a
// preset applies, B pops back to the main menu with focus on the item it left, the touch demo shows
// the touch controls (the stack, focused for back input, draws no focus ring) and its stick moves
// focus through the virtual pad. --vulkan also checks that at least half of the frames reached the
// window, presents the driven menu, and checks that validation (where the layer is installed)
// reported nothing until then. A failed check prints "game-menu-check-failed: <why>" and exits with
// 1; success prints "game-menu-ready (...)". Without Vulkan or a device that presents to the
// window, --vulkan prints why and exits with 77 (1 with WB_REQUIRE_GPU set).
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include <SDL3/SDL_log.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>

#include <widgetbox/app.hpp>
#include <widgetbox/button_prompt.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/scale_preset.hpp>
#include <widgetbox/screen_stack.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/tab_bar.hpp>
#include <widgetbox/test_driver.hpp>
#include <widgetbox/touch_controls.hpp>
#include <widgetbox/widgets.hpp>
#if WB_GAME_MENU_VULKAN
#include <widgetbox/app_vulkan.hpp>
#endif

namespace {

constexpr wb::Size kWindowSize{960, 600};

struct Options {
    bool vulkan = false;
    std::uint64_t frames = 120;
    bool exitAfter = false;
};

Options parseOptions(int argc, char* argv[]) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--vulkan") {
            o.vulkan = true;
        } else if (arg == "--exit") {
            o.exitAfter = true;
        } else if (arg == "--frames" && i + 1 < argc) {
            const std::string_view n = argv[++i];
            std::uint64_t v = 0;
            const auto [end, ec] = std::from_chars(n.data(), n.data() + n.size(), v);
            if (ec != std::errc{} || end != n.data() + n.size() || v == 0)
                throw std::runtime_error("--frames takes a positive whole number");
            o.frames = v;
        } else {
            throw std::runtime_error("unknown argument '" + std::string(arg) +
                                     "' (usage: widgetbox_game_menu [--vulkan] [--frames <n>] [--exit])");
        }
    }
    return o;
}

// A vertical menu that wraps at its ends and remembers the item last focused in it.
wb::Column& menuColumn(wb::Widget& parent) {
    auto& col = parent.add<wb::Column>();
    col.setSpacing(10).setPadding({24, 24, 24, 24});
    col.setFocusGroup(wb::FocusGroup{.vertical = wb::FocusWrap::Wrap, .remember = true});
    return col;
}

// The whole menu: its widgets, and the pointers the checks use.
class GameMenu {
public:
    GameMenu(wb::Context& ctx, wb::Window& win) : ctx_(ctx) {
        auto& root = win.root().add<wb::Canvas>();
        auto& page = root.add<wb::Column>();
        page.layout().anchors = {0, 0, 1, 1};
        page.setSpacing(8).setPadding({16, 16, 16, 16});

        stack_ = &page.add<wb::ScreenStack>();
        stack_->layout().stretch = 1;
        stack_->setTransition({.kind = wb::ScreenTransition::Kind::Slide, .seconds = 0.3f});
        poppedConn_ = stack_->popped.connect([this](wb::Widget& w) { forget(w); });
        buildMain();

        // The prompt bar: what the pad's buttons do, in the family in use (keycaps for the
        // keyboard).
        auto& bar = page.add<wb::Row>();
        bar.setSpacing(24).setPadding({8, 4, 8, 4});
        bar.add<wb::ButtonPrompt>(wb::GamepadButton::A, "Select").setKey(wb::Shortcut{wb::Key::Enter});
        bar.add<wb::ButtonPrompt>(wb::GamepadButton::B, "Back").setKey(wb::Shortcut{wb::Key::Escape});
        auto& tabs = bar.add<wb::Row>();
        tabs.setSpacing(4);
        tabs.add<wb::ButtonPrompt>(wb::GamepadButton::LeftShoulder).setKey(wb::Shortcut{wb::Key::PageUp});
        tabs.add<wb::ButtonPrompt>(wb::GamepadButton::RightShoulder, "Tabs").setKey(wb::Shortcut{wb::Key::PageDown});
        familyLabel_ = &bar.add<wb::Label>("");
        familyConn_ = ctx.inputFamilyChanged.connect([this](wb::InputFamily) { showFamily(); });
        showFamily();

        // The touch layer, over everything: a stick (the virtual pad's left stick, so it moves
        // focus like a real one) at the bottom left, A and B at the bottom right.
        controls_ = &root.add<wb::TouchControls>();
        controls_->layout().anchors = {0, 0, 1, 1};
        stick_ = &controls_->add<wb::VirtualStick>();
        stick_->layout().anchors = {0, 1, 0, 1};
        stick_->layout().offsets = {24, -224, 224, -24};
        stick_->setGamepadStick(wb::GamepadStick::Left);
        auto& a = controls_->add<wb::TouchButton>("A");
        a.layout().anchors = {1, 1, 1, 1};
        a.layout().offsets = {-112, -184, -24, -96};
        a.setGamepadButton(wb::GamepadButton::A);
        auto& b = controls_->add<wb::TouchButton>("B");
        b.layout().anchors = {1, 1, 1, 1};
        b.layout().offsets = {-208, -112, -120, -24};
        b.setGamepadButton(wb::GamepadButton::B);
        stickConn_ = stick_->moved.connect([this](wb::Vec2 v) {
            if (!stickLabel_) return;
            char text[48];
            std::snprintf(text, sizeof text, "Stick: %.2f, %.2f", static_cast<double>(v.x), static_cast<double>(v.y));
            stickLabel_->setText(text);
        });
    }

    wb::ScreenStack& stack() { return *stack_; }
    wb::Widget& mainScreen() { return *main_; }
    wb::Button& playButton() { return *play_; }
    wb::Button& settingsButton() { return *settings_; }
    wb::Widget* settingsScreen() { return settingsScreen_; }
    wb::TabView* settingsTabs() { return tabs_; }
    wb::Widget* touchDemo() { return demo_; }
    wb::Label* stickLabel() { return stickLabel_; }
    wb::TouchControls& controls() { return *controls_; }
    wb::VirtualStick& stick() { return *stick_; }
    wb::Button* presetButton(std::size_t i) { return settingsScreen_ ? presetButtons_[i] : nullptr; }
    bool quitRequested() const { return quitRequested_; }

private:
    void buildMain() {
        main_ = &stack_->push<wb::Column>();
        main_->add<wb::Label>("WIDGETBOX ARENA");
        auto& menu = menuColumn(*main_);
        play_ = &menu.add<wb::Button>("Touch demo");
        play_->onClick([this] { pushTouchDemo(); });
        settings_ = &menu.add<wb::Button>("Settings");
        settings_->onClick([this] { pushSettings(); });
        menu.add<wb::Button>("Quit").onClick([this] { quitRequested_ = true; });
    }

    void pushSettings() {
        auto& screen = stack_->push<wb::Column>();
        settingsScreen_ = &screen;
        screen.setSpacing(8);
        screen.add<wb::Label>("Settings");
        tabs_ = &screen.add<wb::TabView>();
        tabs_->layout().stretch = 1;
        tabs_->setShoulderSwitching(true);
        // Display: the scale presets.
        auto& display = menuColumn(tabs_->addPage<wb::Column>(wb::TabInfo{.text = "Display"}));
        presetLabel_ = &display.add<wb::Label>("");
        for (std::size_t i = 0; i < kPresets.size(); ++i) {
            presetButtons_[i] = &display.add<wb::Button>(kPresetNames[i]);
            presetButtons_[i]->onClick([this, i] {
                ctx_.setScalePreset(kPresets[i]());
                showPreset();
            });
        }
        showPreset();
        // Audio and Controls: pages to switch to.
        auto& audio = menuColumn(tabs_->addPage<wb::Column>(wb::TabInfo{.text = "Audio"}));
        audio.add<wb::Switch>("Music").setChecked(true);
        audio.add<wb::Slider>().setValue(0.7f).setAccessibleName("Music volume");
        auto& controls = menuColumn(tabs_->addPage<wb::Column>(wb::TabInfo{.text = "Controls"}));
        controls.add<wb::Switch>("Vibration").setChecked(true);
        controls.add<wb::Switch>("Invert Y");
    }

    void pushTouchDemo() {
        auto& screen = stack_->push<wb::Column>();
        demo_ = &screen;
        screen.setSpacing(10).setPadding({24, 24, 24, 24});
        screen.add<wb::Label>("Touch demo");
        screen.add<wb::Label>("Drag the stick at the bottom left; A and B press the pad's buttons.");
        stickLabel_ = &screen.add<wb::Label>("Stick: 0.00, 0.00");
        // The touch controls show on this screen in every family.
        controls_->setAlwaysVisible(true);
    }

    // A popped screen is destroyed: drop the pointers into it.
    void forget(wb::Widget& w) {
        if (&w == settingsScreen_) {
            settingsScreen_ = nullptr;
            tabs_ = nullptr;
            presetLabel_ = nullptr;
            presetButtons_ = {};
        }
        if (&w == demo_) {
            demo_ = nullptr;
            stickLabel_ = nullptr;
            controls_->setAlwaysVisible(false);
        }
    }

    void showPreset() {
        if (!presetLabel_) return;
        std::string shown = ctx_.scalePreset().name;
        for (std::size_t i = 0; i < kPresets.size(); ++i)
            if (kPresets[i]().name == shown) shown = kPresetNames[i];
        presetLabel_->setText("Scale preset: " + shown);
    }

    void showFamily() {
        static constexpr std::array<const char*, 6> kNames{"Keyboard and mouse", "Touch", "Xbox", "PlayStation",
                                                           "Nintendo", "Gamepad"};
        familyLabel_->setText(std::string("Input: ") + kNames[static_cast<std::size_t>(ctx_.inputFamily())]);
    }

    static constexpr std::array<wb::ScalePreset (*)(), 4> kPresets{&wb::presets::desktop, &wb::presets::tv,
                                                                    &wb::presets::handheld, &wb::presets::phone};
    static constexpr std::array<const char*, 4> kPresetNames{"Desktop", "TV", "Handheld", "Phone"};

    wb::Context& ctx_;
    wb::ScreenStack* stack_ = nullptr;
    wb::Widget* main_ = nullptr;
    wb::Button* play_ = nullptr;
    wb::Button* settings_ = nullptr;
    wb::Widget* settingsScreen_ = nullptr;
    wb::TabView* tabs_ = nullptr;
    wb::Label* presetLabel_ = nullptr;
    std::array<wb::Button*, 4> presetButtons_{};
    wb::Widget* demo_ = nullptr;
    wb::Label* stickLabel_ = nullptr;
    wb::Label* familyLabel_ = nullptr;
    wb::TouchControls* controls_ = nullptr;
    wb::VirtualStick* stick_ = nullptr;
    bool quitRequested_ = false;
    wb::ScopedConnection poppedConn_, familyConn_, stickConn_;
};

// ---- The headless drive (--exit) ----

bool within(const wb::Widget* w, const wb::Widget& ancestor) {
    for (; w; w = w->parent())
        if (w == &ancestor) return true;
    return false;
}

// Drives the menu as a player would, with the pad and by touch, and checks what each step
// did. Returns why it failed, or "" (and `focusRing`, what the stack looked like with the
// touch demo on top, for the success line).
std::string drive(wb::Context& ctx, wb::Window& win, GameMenu& m, std::string& focusRing) {
    constexpr double kSlide = 0.5;  // past a screen's transition (0.3 s)
    wb::TestDriver ui(win);
    ui.connectPad(wb::GamepadType::Xbox);
    ctx.setInputFamily(wb::InputFamily::Xbox);
    ui.wait(kSlide);
    if (m.stack().depth() != 1 || m.stack().top() != &m.mainScreen()) return "the main menu is not the only screen";
    if (!m.playButton().hasFocus()) {
        // Nothing focused yet: the first D-pad press focuses the first item.
        ui.pad(wb::GamepadButton::DPadDown);
        if (!m.playButton().hasFocus()) return "the first item did not take focus";
    }
    ui.pad(wb::GamepadButton::DPadDown);
    if (!m.settingsButton().hasFocus()) return "D-pad down did not move focus to Settings";
    ui.pad(wb::GamepadButton::A);
    ui.wait(kSlide);
    if (m.stack().depth() != 2 || !m.settingsScreen() || m.stack().top() != m.settingsScreen())
        return "A on Settings did not push the settings";
    if (!within(win.focusedWidget(), *m.settingsScreen())) return "focus is not inside the settings";
    wb::TabView& tabs = *m.settingsTabs();
    ui.pad(wb::GamepadButton::RightShoulder);
    if (tabs.current() != std::optional<std::size_t>{1}) return "RB did not switch to the second tab";
    ui.pad(wb::GamepadButton::LeftShoulder);
    if (tabs.current() != std::optional<std::size_t>{0}) return "LB did not switch back to the first tab";
    m.presetButton(1)->focus();
    ui.pad(wb::GamepadButton::A);
    if (ctx.scalePreset().name != wb::presets::tv().name) return "the TV preset did not apply";
    if (!(win.safeRect().x > 0)) return "the TV preset left no overscan margin";
    m.presetButton(0)->focus();
    ui.pad(wb::GamepadButton::A);
    if (ctx.scalePreset().name != wb::presets::desktop().name) return "the Desktop preset did not apply";
    ui.pad(wb::GamepadButton::B);
    ui.wait(kSlide);
    if (m.stack().depth() != 1 || m.stack().top() != &m.mainScreen()) return "B did not pop back to the main menu";
    if (!m.settingsButton().hasFocus()) return "focus did not return to Settings after B";

    // The touch demo: nothing on it is focusable, so the stack itself holds focus.
    ui.pad(wb::GamepadButton::DPadUp);
    if (!m.playButton().hasFocus()) return "D-pad up did not move focus to the touch demo item";
    ui.pad(wb::GamepadButton::A);
    ui.wait(kSlide);
    if (!m.touchDemo() || m.stack().top() != m.touchDemo()) return "A did not push the touch demo";
    if (!m.controls().visible()) return "the touch controls do not show on the touch demo";
    // Does the focused stack draw a focus ring around the whole screen? Paint with and without
    // that focus and compare.
    const bool stackFocused = win.focusedWidget() == &m.stack();
    const std::size_t withFocus = ctx.paintWindow(win).vertices.size();
    win.clearFocus();
    ui.wait(0);
    const std::size_t withoutFocus = ctx.paintWindow(win).vertices.size();
    if (stackFocused) m.stack().focus();
    ui.wait(0);
    focusRing = std::string("stack focused ") + (stackFocused ? "yes" : "no") + ", focus visible " +
                (win.focusVisible() ? "yes" : "no") + ", ring colour alpha " +
                std::to_string(m.stack().style().focusRing.color.a) + ", focus adds " +
                std::to_string(static_cast<long long>(withFocus) - static_cast<long long>(withoutFocus)) +
                " vertices";
    // Ruling R10: the stack holds focus only for back input and draws no ring.
    if (withFocus != withoutFocus) return "the focused screen stack drew a focus ring";
    // The stick is looked at while the finger holds it, so the touch is sent in its parts.
    using A = wb::PointerAction;
    constexpr auto T = wb::PointerType::Touch;
    const wb::Vec2 c = m.stick().mapRectToWindow(m.stick().bounds()).center();
    ui.send(wb::PointerEvent{A::Down, T, c, 0, 1});
    ui.send(wb::PointerEvent{A::Move, T, {c.x + 60, c.y}, 0, 1});
    ui.wait(1.0 / 60);
    if (!(m.stick().value().x > 0.5f)) return "the stick did not follow the finger";
    if (!m.stickLabel() || m.stickLabel()->text() == "Stick: 0.00, 0.00") return "the demo did not show the stick";
    ui.send(wb::PointerEvent{A::Up, T, {c.x + 60, c.y}, 0, 1});
    ctx.setInputFamily(wb::InputFamily::Xbox);
    ui.pad(wb::GamepadButton::B);
    ui.wait(kSlide);
    if (m.stack().top() != &m.mainScreen() || !m.playButton().hasFocus())
        return "B did not return from the touch demo to its item";
    if (m.controls().visible()) return "the touch controls still show with a pad in use";

    // Touch on the main menu: the controls show, and the stick moves focus through the virtual pad.
    ctx.setInputFamily(wb::InputFamily::Touch);
    ui.wait(kSlide);
    if (!m.controls().visible()) return "the touch controls do not show in the Touch family";
    const wb::Vec2 s = m.stick().mapRectToWindow(m.stick().bounds()).center();
    ui.swipe(m.stick(), wb::Vec2{s.x, s.y + 60});
    if (!m.settingsButton().hasFocus()) return "the virtual stick did not move focus down";
    return "";
}

int failCheck(const std::string& why) {
    SDL_Log("game-menu-check-failed: %s", why.c_str());
    return 1;
}

int run(const Options& o) {
    wb::AppOptions options{.title = "WidgetBox game menu", .size = kWindowSize};
    if (o.vulkan) {
#if WB_GAME_MENU_VULKAN
        options.title += " (Vulkan)";
        // Validation where the layer is installed. SDL's log gets each message, also those of the
        // App's constructor and destructor.
        options.renderer = wb::vulkan::appRenderer({.validation = true});
#else
        SDL_Log("built without widgetbox::app_vulkan (it needs WIDGETBOX_BACKEND_VULKAN=ON)");
        return 77;
#endif
    }
    wb::App app{std::move(options)};
    // The App would go on with a new device; a smoke run fails instead (iterate() throws this).
    if (o.exitAfter)
        app.setLifecycleHandler([](wb::Lifecycle e) {
            if (e == wb::Lifecycle::DeviceReset) throw std::runtime_error("the GPU device was lost during the run");
        });
    app.setContinuous(o.exitAfter);  // a smoke run draws every frame; an idle menu waits for input
    GameMenu menu(app.context(), app.window());
    while (app.iterate(true))
        if (menu.quitRequested() || (o.exitAfter && app.frameCount() >= o.frames)) app.quit(0);
    if (!o.exitAfter) return 0;
    if (app.frameCount() < o.frames) return failCheck("the app quit before its frames");
    std::string ring;
    if (const std::string why = drive(app.context(), app.window(), menu, ring); !why.empty()) return failCheck(why);
    std::string where = "wb::App";
#if WB_GAME_MENU_VULKAN
    if (o.vulkan) {
        if (!wb::vulkan::presenterOf(app)) return failCheck("the App did not run on Vulkan (WIDGETBOX_APP_HEADLESS?)");
        // The App draws again after a frame that the window missed, so a few may be missing.
        const std::uint64_t& presented = wb::vulkan::presenterOf(app)->stats().framesPresented;
        if (presented < (o.frames + 1) / 2) return failCheck("fewer than half of the frames reached the window");
        // The driven menu on the GPU too (every screen and the touch layer were drawn).
        // A display that stalls for a moment gives no image: up to ten tries in about a second.
        const std::uint64_t before = presented;
        for (int tries = 0; tries < 10 && presented == before; ++tries) {
            if (tries > 0) SDL_Delay(100);
            app.context().requestRedraw();
            app.iterate(false);
        }
        if (presented == before) return failCheck("the driven menu was not presented");
        wb::vulkan::Device& device = *wb::vulkan::deviceOf(app);
        if (!device.waitIdle()) return failCheck("the GPU device was lost");
        if (device.messageCount(wb::vulkan::MessageSeverity::Warning) != 0)
            return failCheck("Vulkan validation reported messages");
        where = std::to_string(presented) + " presented, wb::vulkan on " + std::string(device.deviceName());
    }
#endif
    SDL_Log("game-menu-ready (%llu frames, %s; touch demo: %s)", static_cast<unsigned long long>(app.frameCount()),
            where.c_str(), ring.c_str());
    return 0;
}

}  // namespace

int main(int argc, char* argv[]) try {
    return run(parseOptions(argc, argv));
#if WB_GAME_MENU_VULKAN
} catch (const wb::vulkan::Unavailable& e) {
    SDL_Log("Vulkan unavailable: %s", e.what());
    const char* require = SDL_getenv("WB_REQUIRE_GPU");
    return (require && *require) ? 1 : 77;
#endif
} catch (const wb::TestDriverError& e) {  // something a player could not do
    std::fprintf(stderr, "game_menu smoke: %s\n", e.what());
    return 1;
} catch (const std::exception& e) {
    std::fprintf(stderr, "game_menu: %s\nWithout a usable GPU, try WIDGETBOX_APP_HEADLESS=1.\n", e.what());
    return 1;
}
