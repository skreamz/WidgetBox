// The mobile smoke app. The Android and iOS smoke scripts drive it and wait for its log lines,
// each "WB_SMOKE ..." at INFO in SDL_LOG_CATEGORY_APPLICATION (logcat on Android, the console
// on iOS, stderr on the desktop). The marker texts are an interface: keep them in step with
// tools/mobile/android_smoke.sh and tools/mobile/ios_smoke.sh.
//
// Flags: --wb-smoke-continuous requests a redraw every frame; --wb-smoke-exit-after=<n> quits
// after n frames.
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <widgetbox/app.hpp>
#include <widgetbox/item_model.hpp>
#include <widgetbox/list_view.hpp>
#include <widgetbox/main.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/text_field.hpp>
#include <widgetbox/widgets.hpp>

// A literal format, so SDL_LogInfo's printf checking still applies.
#define WB_SMOKE_LOG(...) SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE " __VA_ARGS__)

namespace {

const char* lifecycleName(wb::Lifecycle e) {
    switch (e) {
    case wb::Lifecycle::WillEnterBackground: return "WillEnterBackground";
    case wb::Lifecycle::DidEnterBackground: return "DidEnterBackground";
    case wb::Lifecycle::WillEnterForeground: return "WillEnterForeground";
    case wb::Lifecycle::DidEnterForeground: return "DidEnterForeground";
    case wb::Lifecycle::LowMemory: return "LowMemory";
    case wb::Lifecycle::Terminating: return "Terminating";
    case wb::Lifecycle::DeviceReset: return "DeviceReset";
    }
    return "Unknown";
}

// The text field the scripts type into: focusing it starts text input (the on-screen keyboard on
// phones), and every edit logs the whole text ("text=<text>", from `changed`). While it has focus
// it consumes Back ("probe back"): Back with the keyboard up only closes the keyboard, so it
// never counts as the app's Back (onBack).
class TextProbe : public wb::TextField {
public:
    TextProbe() {
        setPlaceholder("Tap here, then type");
        // One typed string may arrive in several events: the whole text is logged each time.
        onChange([](const std::string& text) { WB_SMOKE_LOG("text=%s", text.c_str()); });
    }

    bool handleEvent(const wb::Event& e) override {
        if (const auto* k = std::get_if<wb::KeyEvent>(&e); k && k->key == wb::Key::Back) {
            if (k->down) WB_SMOKE_LOG("probe back");
            return true;
        }
        return wb::TextField::handleEvent(e);
    }
};

struct Flags {
    bool continuous = false;
    std::uint64_t exitAfter = 0;  // 0: never
};

Flags parseFlags(int argc, char* argv[]) {
    Flags f;
    constexpr std::string_view exitAfter = "--wb-smoke-exit-after=";
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--wb-smoke-continuous") {
            f.continuous = true;
        } else if (arg.starts_with(exitAfter)) {
            const std::string_view n = arg.substr(exitAfter.size());
            std::uint64_t v = 0;
            const auto [end, ec] = std::from_chars(n.data(), n.data() + n.size(), v);
            if (ec == std::errc{} && end == n.data() + n.size()) f.exitAfter = v;
            else SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE ignoring %s", argv[i]);
        }
    }
    return f;
}

int runSmoke(const Flags& flags) {
    wb::App app{"WidgetBox smoke", {480, 800}};

    auto& page = app.window().root().add<wb::Column>();
    page.setSpacing(8).setPadding(wb::Insets::all(16));
    page.add<wb::Label>("WidgetBox smoke");
    // The button, the list and the probe share the spare height 2:1:2, so the scripts' tap at 35%
    // of the screen hits the button, their swipe between 55% and 45% the list, and their tap at
    // 80% the probe.
    auto& tap = page.add<wb::Button>("Tap");
    tap.layout().stretch = 2;
    tap.onClick([] { WB_SMOKE_LOG("tap"); });
    // A 10 000-row list the scripts swipe: "list-scrolled" once its offset passes one row.
    std::vector<std::string> rows;
    rows.reserve(10000);
    for (int i = 1; i <= 10000; ++i) rows.push_back("Row " + std::to_string(i));
    auto& list = page.add<wb::ListView>();
    list.setModel(std::make_shared<wb::StringListModel>(std::move(rows)));
    // A ScrollArea measures as tall as it may be: preferred 0 leaves its height to the stretch.
    list.layout().preferred.h = 0;
    list.layout().stretch = 1;
    bool loggedScrolled = false;
    list.onScrolled([&](wb::Vec2 offset) {
        if (!loggedScrolled && offset.y > list.rowHeight()) {
            loggedScrolled = true;
            WB_SMOKE_LOG("list-scrolled");
        }
    });
    auto& probe = page.add<TextProbe>();
    probe.layout().stretch = 2;

    // Keyboard markers: while the probe has focus, and after it lost focus until the keyboard is
    // gone, every change of the on-screen keyboard is logged: "keyboard=1" when it shows,
    // "keyboard=0" when it hides (the user may hide it with Back while the probe keeps focus, and
    // a tap on the probe brings it back).
    bool keyboardShown = false, awaitHidden = false;
    probe.blurred.connect([&] { awaitHidden = keyboardShown; });

    bool backHandled = false;
    app.onBack([&] {
        if (backHandled) return false;  // the system action: Android finishes or backgrounds it
        backHandled = true;
        WB_SMOKE_LOG("back handled");
        return true;
    });

    bool awaitResumeFrame = false;
    std::uint64_t framesAtResume = 0;
    app.onLifecycle([&](wb::Lifecycle e) {
        WB_SMOKE_LOG("lifecycle=%s suspended=%d", lifecycleName(e), app.context().suspended() ? 1 : 0);
        if (e == wb::Lifecycle::DidEnterForeground) {
            awaitResumeFrame = true;
            framesAtResume = app.frameCount();
        }
    });

    bool loggedFrame1 = false, loggedFrame10 = false;
    std::string lastGeometry;
    while (app.iterate(true)) {
        const std::uint64_t frames = app.frameCount();
        if (frames >= 1 && !loggedFrame1) {
            loggedFrame1 = true;
            WB_SMOKE_LOG("frames=1");
        }
        if (frames >= 10 && !loggedFrame10) {
            loggedFrame10 = true;
            WB_SMOKE_LOG("frames=10");
        }
        if (awaitResumeFrame && frames > framesAtResume) {
            awaitResumeFrame = false;
            WB_SMOKE_LOG("frame-after-resume");
        }

        if (frames >= 1) {
            const wb::Window& w = app.window();
            const wb::Insets s = w.safeInsets();
            char geometry[160];
            std::snprintf(geometry, sizeof geometry, "size=%.0fx%.0f dpi=%g safe=%.0f,%.0f,%.0f,%.0f",
                          static_cast<double>(w.size().w), static_cast<double>(w.size().h),
                          static_cast<double>(w.dpiScale()), static_cast<double>(s.left),
                          static_cast<double>(s.top), static_cast<double>(s.right),
                          static_cast<double>(s.bottom));
            if (lastGeometry != geometry) {
                lastGeometry = geometry;
                WB_SMOKE_LOG("%s", geometry);
            }
        }

        // Once "hello" was typed, focus the button: that stops text input and closes the
        // keyboard before the script presses Back.
        if (probe.hasFocus() && probe.text().ends_with("hello")) tap.focus();

        if (probe.hasFocus() || awaitHidden) {
            const bool shown = SDL_ScreenKeyboardShown(app.platform().sdlWindow(app.window().id()));
            if (shown != keyboardShown) {
                keyboardShown = shown;
                WB_SMOKE_LOG("keyboard=%d", shown ? 1 : 0);
            }
            if (!shown) awaitHidden = false;
        }

        if (flags.exitAfter > 0 && frames >= flags.exitAfter) app.quit(0);
        if (flags.continuous) app.context().requestRedraw();
    }
    return 0;  // every quit path (exit-after, Back, SDL_EVENT_QUIT, Terminating) quits with 0
}

}  // namespace

int main(int argc, char* argv[]) {
    int code = 1;
    try {
        code = runSmoke(parseFlags(argc, argv));
    } catch (const std::exception& e) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE error: %s", e.what());
    }
    WB_SMOKE_LOG("quit code=%d", code);
    return code;
}
