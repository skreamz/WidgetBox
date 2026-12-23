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
// By default it runs through wb::App (the SDL3 renderer). With --vulkan the same window runs on
// wb::vulkan: an SDL Vulkan window, wb::vulkan::Device, Renderer and Presenter.
//
// Flags: --vulkan; --frames <n> (default 120) and --exit, which quits after n frames and then
// drives the menu headlessly and checks it (the smoke tests run "--frames 120 --exit" under the
// offscreen video driver): D-pad down moves focus, A pushes the settings, RB and LB switch tabs,
// a preset applies, B pops back to the main menu with focus on the item it left, the touch demo
// shows the touch controls (the stack, focused for back input, draws no focus ring) and its
// stick moves focus through the virtual pad. --vulkan also
// checks that validation (where the layer is installed) reported nothing. A failed check prints
// "game-menu-check-failed: <why>" and exits with 1; success prints "game-menu-ready (...)".
// Without a Vulkan loader or a device that presents to the window, --vulkan prints why and exits
// with 77 (1 with WB_REQUIRE_GPU set).
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

#include <SDL3/SDL_log.h>
#include <SDL3/SDL_stdinc.h>

#include <widgetbox/app.hpp>
#include <widgetbox/button_prompt.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/scale_preset.hpp>
#include <widgetbox/screen_stack.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/tab_bar.hpp>
#include <widgetbox/touch_controls.hpp>
#include <widgetbox/widgets.hpp>
#if WB_GAME_MENU_VULKAN
#include <widgetbox/vulkan.hpp>
#if WB_SDL3_HAS_TEXT
#include <widgetbox/text.hpp>
#endif
// After vulkan.hpp: SDL then uses <vulkan/vulkan_core.h>'s handle types.
#include <SDL3/SDL_vulkan.h>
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

// Drives the menu as a player would, through queued pad and touch events, and checks what each
// step did. Returns why it failed, or "" (and `focusRing`, what the stack looked like with the
// touch demo on top, for the success line).
std::string drive(wb::Context& ctx, wb::Window& win, GameMenu& m, std::string& focusRing) {
    // Past every transition (the Slide takes 0.3 s).
    const auto settle = [&ctx] {
        ctx.update(0);
        ctx.update(0.5);
        ctx.update(0);
    };
    const auto press = [&](wb::GamepadButton b) {
        ctx.queueEvent(win.id(), wb::GamepadEvent{b, true, 0});
        ctx.update(0);
        ctx.queueEvent(win.id(), wb::GamepadEvent{b, false, 0});
        settle();
    };
    ctx.queueGamepadDevice({.gamepadId = 0, .connected = true, .type = wb::GamepadType::Xbox, .name = "Smoke pad"});
    ctx.setInputFamily(wb::InputFamily::Xbox);
    settle();
    if (m.stack().depth() != 1 || m.stack().top() != &m.mainScreen()) return "the main menu is not the only screen";
    if (!m.playButton().hasFocus()) {
        // Nothing focused yet: the first D-pad press focuses the first item.
        press(wb::GamepadButton::DPadDown);
        if (!m.playButton().hasFocus()) return "the first item did not take focus";
    }
    press(wb::GamepadButton::DPadDown);
    if (!m.settingsButton().hasFocus()) return "D-pad down did not move focus to Settings";
    press(wb::GamepadButton::A);
    if (m.stack().depth() != 2 || !m.settingsScreen() || m.stack().top() != m.settingsScreen())
        return "A on Settings did not push the settings";
    if (!within(win.focusedWidget(), *m.settingsScreen())) return "focus is not inside the settings";
    wb::TabView& tabs = *m.settingsTabs();
    press(wb::GamepadButton::RightShoulder);
    if (tabs.current() != std::optional<std::size_t>{1}) return "RB did not switch to the second tab";
    press(wb::GamepadButton::LeftShoulder);
    if (tabs.current() != std::optional<std::size_t>{0}) return "LB did not switch back to the first tab";
    m.presetButton(1)->focus();
    press(wb::GamepadButton::A);
    if (ctx.scalePreset().name != wb::presets::tv().name) return "the TV preset did not apply";
    if (!(win.safeRect().x > 0)) return "the TV preset left no overscan margin";
    m.presetButton(0)->focus();
    press(wb::GamepadButton::A);
    if (ctx.scalePreset().name != wb::presets::desktop().name) return "the Desktop preset did not apply";
    press(wb::GamepadButton::B);
    if (m.stack().depth() != 1 || m.stack().top() != &m.mainScreen()) return "B did not pop back to the main menu";
    if (!m.settingsButton().hasFocus()) return "focus did not return to Settings after B";

    // The touch demo: nothing on it is focusable, so the stack itself holds focus.
    press(wb::GamepadButton::DPadUp);
    if (!m.playButton().hasFocus()) return "D-pad up did not move focus to the touch demo item";
    press(wb::GamepadButton::A);
    if (!m.touchDemo() || m.stack().top() != m.touchDemo()) return "A did not push the touch demo";
    if (!m.controls().visible()) return "the touch controls do not show on the touch demo";
    // Does the focused stack draw a focus ring around the whole screen? Paint with and without
    // that focus and compare.
    const bool stackFocused = win.focusedWidget() == &m.stack();
    const std::size_t withFocus = ctx.paintWindow(win).vertices.size();
    win.clearFocus();
    ctx.update(0);
    const std::size_t withoutFocus = ctx.paintWindow(win).vertices.size();
    if (stackFocused) m.stack().focus();
    ctx.update(0);
    focusRing = std::string("stack focused ") + (stackFocused ? "yes" : "no") + ", focus visible " +
                (win.focusVisible() ? "yes" : "no") + ", ring colour alpha " +
                std::to_string(m.stack().style().focusRing.color.a) + ", focus adds " +
                std::to_string(static_cast<long long>(withFocus) - static_cast<long long>(withoutFocus)) +
                " vertices";
    // Ruling R10: the stack holds focus only for back input and draws no ring.
    if (withFocus != withoutFocus) return "the focused screen stack drew a focus ring";
    using A = wb::PointerAction;
    constexpr auto T = wb::PointerType::Touch;
    const wb::Vec2 c = m.stick().mapRectToWindow(m.stick().bounds()).center();
    ctx.queueEvent(win.id(), wb::PointerEvent{A::Down, T, c, 0, 1});
    ctx.update(0);
    ctx.queueEvent(win.id(), wb::PointerEvent{A::Move, T, {c.x + 60, c.y}, 0, 1});
    ctx.update(1.0 / 60);
    if (!(m.stick().value().x > 0.5f)) return "the stick did not follow the finger";
    if (!m.stickLabel() || m.stickLabel()->text() == "Stick: 0.00, 0.00") return "the demo did not show the stick";
    ctx.queueEvent(win.id(), wb::PointerEvent{A::Up, T, {c.x + 60, c.y}, 0, 1});
    ctx.update(0);
    ctx.setInputFamily(wb::InputFamily::Xbox);
    press(wb::GamepadButton::B);
    if (m.stack().top() != &m.mainScreen() || !m.playButton().hasFocus())
        return "B did not return from the touch demo to its item";
    if (m.controls().visible()) return "the touch controls still show with a pad in use";

    // Touch on the main menu: the controls show, and the stick moves focus through the virtual pad.
    ctx.setInputFamily(wb::InputFamily::Touch);
    settle();
    if (!m.controls().visible()) return "the touch controls do not show in the Touch family";
    const wb::Vec2 s = m.stick().mapRectToWindow(m.stick().bounds()).center();
    ctx.queueEvent(win.id(), wb::PointerEvent{A::Down, T, s, 0, 1});
    ctx.update(0);
    ctx.queueEvent(win.id(), wb::PointerEvent{A::Move, T, {s.x, s.y + 60}, 0, 1});
    ctx.update(1.0 / 60);
    ctx.update(1.0 / 60);
    ctx.queueEvent(win.id(), wb::PointerEvent{A::Up, T, {s.x, s.y + 60}, 0, 1});
    ctx.update(0);
    if (!m.settingsButton().hasFocus()) return "the virtual stick did not move focus down";
    return "";
}

int failCheck(const std::string& why) {
    SDL_Log("game-menu-check-failed: %s", why.c_str());
    return 1;
}

int runApp(const Options& o) {
    wb::App app{wb::AppOptions{.title = "WidgetBox game menu", .size = kWindowSize}};
    GameMenu menu(app.context(), app.window());
    while (app.iterate(true)) {
        if (menu.quitRequested()) app.quit(0);
        if (o.exitAfter) {
            // A smoke run draws every frame (an idle menu would otherwise wait for input).
            app.context().requestRedraw();
            if (app.frameCount() >= o.frames) app.quit(0);
        }
    }
    if (!o.exitAfter) return 0;
    if (app.frameCount() < o.frames) return failCheck("the app quit before its frames");
    std::string ring;
    if (const std::string why = drive(app.context(), app.window(), menu, ring); !why.empty()) return failCheck(why);
    SDL_Log("game-menu-ready (%llu frames, wb::App; touch demo: %s)", static_cast<unsigned long long>(app.frameCount()),
            ring.c_str());
    return 0;
}

#if WB_GAME_MENU_VULKAN

// No usable Vulkan here (exit 77), as opposed to a failure (1).
struct Unavailable : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// SDL, the loader and the window, released in reverse order.
struct SdlSession {
    bool loader = false;
    SDL_Window* window = nullptr;
    SdlSession() {
        if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) throw Unavailable(std::string("SDL_Init: ") + SDL_GetError());
    }
    ~SdlSession() {
        if (window) SDL_DestroyWindow(window);
        if (loader) SDL_Vulkan_UnloadLibrary();
        SDL_Quit();
    }
    SdlSession(const SdlSession&) = delete;
    SdlSession& operator=(const SdlSession&) = delete;
};

// The same menu on wb::vulkan: SDL's Vulkan window, a Device (validation where the layer is
// installed), a Renderer and a Presenter. Members are destroyed bottom up: the menu, the
// Presenter, then the Context (after detaching the renderer), the Platform, the Renderer, the
// Device and SDL.
class VulkanMenu {
public:
    ~VulkanMenu() {
        if (presenter_) presenter_->waitIdle();
        menu_.reset();
        presenter_.reset();
        ctx_.setRenderer(nullptr);
    }

    int run(const Options& o) {
        if (!SDL_Vulkan_LoadLibrary(nullptr)) throw Unavailable(std::string("no Vulkan loader: ") + SDL_GetError());
        sdl_.loader = true;
        auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
        if (!gipa) throw Unavailable(std::string("no vkGetInstanceProcAddr: ") + SDL_GetError());
        Uint32 extensionCount = 0;
        const char* const* extensions = SDL_Vulkan_GetInstanceExtensions(&extensionCount);
        if (!extensions) throw Unavailable(std::string("no surface instance extensions: ") + SDL_GetError());
        sdl_.window = SDL_CreateWindow("WidgetBox game menu (Vulkan)", static_cast<int>(kWindowSize.w),
                                       static_cast<int>(kWindowSize.h),
                                       SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if (!sdl_.window) throw std::runtime_error(std::string("SDL_CreateWindow: ") + SDL_GetError());

        wb::vulkan::DeviceCreateInfo di;
        di.getInstanceProcAddr = gipa;
        for (Uint32 i = 0; i < extensionCount; ++i) di.instanceExtensions.emplace_back(extensions[i]);
        di.validation = true;  // where the layer is installed; every message fails the --exit check
        di.onMessage = [](wb::vulkan::MessageSeverity, std::string_view text) {
            SDL_Log("validation: %.*s", static_cast<int>(text.size()), text.data());
        };
        SDL_Window* sdlWindow = sdl_.window;
        di.createSurface = [sdlWindow](VkInstance instance) {
            VkSurfaceKHR s = VK_NULL_HANDLE;
            if (!SDL_Vulkan_CreateSurface(sdlWindow, instance, nullptr, &s)) return VkSurfaceKHR{VK_NULL_HANDLE};
            return s;
        };
        std::string error;
        device_ = wb::vulkan::Device::create(di, &error);
        if (!device_) throw Unavailable("no Vulkan device for the window's surface: " + error);
        if (device_->surface() == VK_NULL_HANDLE) throw Unavailable(std::string("no surface: ") + SDL_GetError());
        renderer_ = wb::vulkan::Renderer::create(device_->rendererInfo(2), &error);
        if (!renderer_) throw std::runtime_error("Renderer::create: " + error);

        wb::Window& w = ctx_.createWindow({.title = "WidgetBox game menu", .size = kWindowSize,
                                           .clearBackground = true});
        platform_.attachWindow(w, sdl_.window);
        ctx_.setPlatform(&platform_);
        ctx_.setRenderer(renderer_.get());
        ctx_.setWakeHook(platform_.wakeHook());
#if WB_SDL3_HAS_TEXT
        wb::text::install(ctx_);
#endif
        platform_.syncWindows(ctx_);

        VkExtent2D px = pixelSize();
        wb::vulkan::PresenterCreateInfo pi;
        pi.surface = device_->surface();
        pi.window = w.id();
        pi.extent = px;
        presenter_ = wb::vulkan::Presenter::create(*device_, *renderer_, pi, &error);
        if (!presenter_) throw std::runtime_error("Presenter::create: " + error);
        menu_ = std::make_unique<GameMenu>(ctx_, w);

        std::uint64_t presented = 0;
        Uint64 last = SDL_GetTicksNS();
        bool running = true;
        // Renders and presents one frame; false when the run must stop.
        const auto frame = [&](double dt) {
            ctx_.update(dt);
            ctx_.render();
            wb::vulkan::Frame f = renderer_->takeFrame();
            switch (presenter_->present(f)) {
                case wb::vulkan::Presenter::Status::Presented: ++presented; break;
                case wb::vulkan::Presenter::Status::Skipped:
                case wb::vulkan::Presenter::Status::OutOfDate: SDL_WaitEventTimeout(nullptr, 10); break;
                case wb::vulkan::Presenter::Status::DeviceLost: throw std::runtime_error("the device was lost");
                case wb::vulkan::Presenter::Status::SurfaceLost: throw std::runtime_error("the surface was lost");
                case wb::vulkan::Presenter::Status::Failed: throw std::runtime_error("Presenter::present failed");
            }
        };
        while (running) {
            SDL_Event e;
            while (SDL_PollEvent(&e)) {
                if (e.type == SDL_EVENT_QUIT) running = false;
                platform_.processEvent(ctx_, e);
            }
            if (!running || menu_->quitRequested()) break;
            platform_.syncWindows(ctx_);
            if (const VkExtent2D now = pixelSize(); now.width != px.width || now.height != px.height) {
                px = now;
                presenter_->resize(px);
            }
            // --exit steps a fixed 1/60 s, so a smoke run is the same on every machine.
            const Uint64 ticks = SDL_GetTicksNS();
            const double dt = o.exitAfter ? 1.0 / 60 : static_cast<double>(ticks - last) * 1e-9;
            last = ticks;
            frame(dt);
            if (o.exitAfter && presented >= o.frames) running = false;
        }
        if (!o.exitAfter) {
            presenter_->waitIdle();
            return 0;
        }
        if (presented < o.frames) return failCheck("the window closed before its frames");
        std::string ring;
        if (const std::string why = drive(ctx_, w, *menu_, ring); !why.empty()) return failCheck(why);
        frame(0);  // the driven menu on the GPU too (every screen and the touch layer were drawn)
        presenter_->waitIdle();
        if (device_->messageCount(wb::vulkan::MessageSeverity::Warning) != 0)
            return failCheck("Vulkan validation reported messages");
        SDL_Log("game-menu-ready (%llu frames, wb::vulkan on %.*s; touch demo: %s)",
                static_cast<unsigned long long>(presented), static_cast<int>(device_->deviceName().size()),
                device_->deviceName().data(), ring.c_str());
        return 0;
    }

private:
    VkExtent2D pixelSize() const {
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(sdl_.window, &pw, &ph);
        return {static_cast<std::uint32_t>(pw > 0 ? pw : 0), static_cast<std::uint32_t>(ph > 0 ? ph : 0)};
    }

    SdlSession sdl_;
    std::unique_ptr<wb::vulkan::Device> device_;
    std::unique_ptr<wb::vulkan::Renderer> renderer_;
    wb::sdl3::Platform platform_;
    wb::Context ctx_;
    std::unique_ptr<wb::vulkan::Presenter> presenter_;
    std::unique_ptr<GameMenu> menu_;
};

int runVulkan(const Options& o) {
    try {
        auto menu = std::make_unique<VulkanMenu>();
        return menu->run(o);
    } catch (const Unavailable& e) {
        SDL_Log("Vulkan unavailable: %s", e.what());
        const char* require = SDL_getenv("WB_REQUIRE_GPU");
        return (require && *require) ? 1 : 77;
    }
}

#else

int runVulkan(const Options&) {
    SDL_Log("built without widgetbox::vulkan (WIDGETBOX_BACKEND_VULKAN=OFF)");
    return 77;
}

#endif

}  // namespace

#if WB_GAME_MENU_VULKAN && defined(__GNUC__)
// LeakSanitizer builds: third-party leaks of SDL video init and the Vulkan driver, as in
// tests/mobile/vulkan_smoke_app.cpp.
extern "C" __attribute__((used)) const char* __lsan_default_suppressions() {
    return "leak:libdbus-1.so\nleak:pthread_once\n";
}
#endif

int main(int argc, char* argv[]) try {
    const Options o = parseOptions(argc, argv);
    return o.vulkan ? runVulkan(o) : runApp(o);
} catch (const std::exception& e) {
    std::fprintf(stderr, "game_menu: %s\nWithout a usable GPU, try WIDGETBOX_APP_HEADLESS=1.\n", e.what());
    return 1;
}
