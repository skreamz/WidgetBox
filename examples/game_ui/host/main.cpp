// The game UI example (Layer 3g): a small 3D arena with a game's whole UI over it. See
// host/options.hpp for the flags and docs/guides/game-ui.md for the tour.
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_stdinc.h>

#include <widgetbox/main.hpp>
#include <widgetbox/sdl3.hpp>

#include "host/options.hpp"

namespace game::host {

Options parseOptions(const std::vector<std::string_view>& args) {
    Options o;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        if (arg == "--vulkan") {
            o.vulkan = true;
        } else if (arg == "--headless") {
            o.headless = true;
        } else if (arg == "--tour") {
            o.tour = true;
        } else if (arg == "--exit") {
            o.exitAfter = true;
        } else if (arg == "--frames" && i + 1 < args.size()) {
            const std::string_view n = args[++i];
            std::uint64_t v = 0;
            const auto [end, ec] = std::from_chars(n.data(), n.data() + n.size(), v);
            if (ec != std::errc{} || end != n.data() + n.size() || v == 0)
                throw std::runtime_error("--frames takes a positive whole number");
            o.frames = v;
        } else if (!arg.empty()) {
            throw std::runtime_error("unknown argument '" + std::string(arg) +
                                     "' (usage: widgetbox_game_ui [--vulkan | --headless] [--tour] [--frames <n>] "
                                     "[--exit])");
        }
    }
    // --exit without the tour stops after a fixed number of frames.
    if (o.exitAfter && !o.tour && o.frames == 0) o.frames = 120;
    return o;
}

bool routeTerminalRay(GameUi& ui, const GameWorld& world, wb::Vec2 point, wb::Size viewport, wb::Size layout, bool down,
                      bool up, TerminalPointer pointer) {
    if (!(viewport.w > 0 && viewport.h > 0)) return false;
    const Ray ray = world.camera().rayThrough(point, viewport);
    const wb::Vec2 windowPoint{point.x * layout.w / viewport.w, point.y * layout.h / viewport.h};
    return ui.routeTerminalPointer(world.hitTerminal(ray), down, up, windowPoint, pointer);
}

bool routeTerminalEvent(GameUi& ui, const GameWorld& world, const SDL_Event& e, SDL_Window* window, wb::Size layout) {
    int w = 0, h = 0;
    SDL_GetWindowSize(window, &w, &h);
    const wb::Size viewport{static_cast<float>(w), static_cast<float>(h)};
    switch (e.type) {
        case SDL_EVENT_MOUSE_MOTION:
            if (e.motion.which == SDL_TOUCH_MOUSEID) return false;  // the finger's own events route it
            return routeTerminalRay(ui, world, {e.motion.x, e.motion.y}, viewport, layout, false, false);
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (e.button.which == SDL_TOUCH_MOUSEID || e.button.button != SDL_BUTTON_LEFT) return false;
            return routeTerminalRay(ui, world, {e.button.x, e.button.y}, viewport, layout, e.button.down,
                                    !e.button.down);
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED: {
            const wb::Vec2 p{e.tfinger.x * viewport.w, e.tfinger.y * viewport.h};
            const bool down = e.type == SDL_EVENT_FINGER_DOWN;
            const bool up = e.type == SDL_EVENT_FINGER_UP || e.type == SDL_EVENT_FINGER_CANCELED;
            return routeTerminalRay(ui, world, p, viewport, layout, down, up,
                                    TerminalPointer{.finger = true, .id = static_cast<std::uint64_t>(e.tfinger.fingerID)});
        }
        default: return false;
    }
}

void setTheme(GameUiOptions& options, std::string& text) {
    constexpr const char* kTheme = "game_ui.wbtheme";
    options.themeFile.onDiagnostics = [](std::span<const wb::ThemeDiagnostic> diagnostics) {
        for (const wb::ThemeDiagnostic& d : diagnostics) {
            const std::string line = d.format();
            if (d.severity == wb::ThemeDiagnostic::Severity::Error)
                SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", line.c_str());
            else
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", line.c_str());
        }
    };
#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
    if (std::optional<std::string> read = wb::sdl3::readFile(kTheme)) {
        text = *std::move(read);
        options.themeText = text;
        options.themeFile.watch = false;
        return;
    }
#else
    // sdl3::readFile's order: the working directory, then beside the executable.
    const auto isFile = [](const std::string& path) {
        SDL_PathInfo info{};
        return SDL_GetPathInfo(path.c_str(), &info) && info.type == SDL_PATHTYPE_FILE;
    };
    std::string path = kTheme;
    if (!isFile(path)) {
        const char* base = SDL_GetBasePath();
        path = base ? std::string(base) + kTheme : std::string();
    }
    if (!path.empty() && isFile(path)) {
        options.themePath = std::move(path);
        options.themeFile.watch = true;
        return;
    }
    (void)text;
#endif
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "game_ui.wbtheme: error: cannot read the theme");
}

const char* screenName(ScreenId id) {
    switch (id) {
        case ScreenId::MainMenu: return "main-menu";
        case ScreenId::Lobby: return "lobby";
        case ScreenId::Settings: return "settings";
        case ScreenId::Loading: return "loading";
        case ScreenId::Hud: return "hud";
        case ScreenId::Pause: return "pause";
        case ScreenId::Inventory: return "inventory";
    }
    return "unknown";
}

#if !WB_GAME_UI_VULKAN
int runVulkan(const Options&) {
    SDL_Log("game-ui no-vulkan (built without widgetbox::vulkan)");
    return 77;
}
#endif

}  // namespace game::host

int main(int argc, char* argv[]) try {
    std::vector<std::string_view> args;
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
#if defined(SDL_PLATFORM_IOS)
    // iOS launches apps without arguments: the smoke script passes them in the environment.
    std::string fromEnv;
    if (const char* env = SDL_getenv("WB_GAME_UI_ARGS")) fromEnv = env;
    for (std::size_t at = 0; at < fromEnv.size();) {
        const std::size_t end = std::min(fromEnv.find(' ', at), fromEnv.size());
        if (end > at) args.emplace_back(std::string_view(fromEnv).substr(at, end - at));
        at = end + 1;
    }
#endif
    const game::host::Options o = game::host::parseOptions(args);
    int code = 0;
    if (o.headless) code = game::host::runHeadless(o);
    else if (o.vulkan) code = game::host::runVulkan(o);
    else code = game::host::runSdl3(o);
    if (code != 77) SDL_Log("game-ui-exit code=%d", code);
    return code;
} catch (const std::exception& e) {
    std::fprintf(stderr, "game_ui: %s\n", e.what());
    SDL_Log("game-ui-exit code=1");
    return 1;
}
