// The program on wb::App: the scene and the in-world terminal under the main window's UI, the
// game's step in the App's update handler, the terminal's ray input in its event filter, and what
// the tour checks of the run.
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_video.h>

#include <widgetbox/app.hpp>
#include <widgetbox/sdl3.hpp>

#include "core/screens/hud_screen.hpp"
#include "host/options.hpp"
#include "host/scene_sdl3.hpp"
#include "host/scene_view.hpp"
#include "host/tour.hpp"
#if WB_GAME_UI_VULKAN
#include <widgetbox/app_vulkan.hpp>

#include "host/scene_vulkan.hpp"
#endif

namespace game::host {

namespace {

// SDL_GPU's messages at WARN or above, counted for --exit runs and forwarded to SDL's default
// output. SDL's Vulkan backend also warns about what the driver lacks, at device and swapchain
// creation (the Android emulator's SwiftShader logs all three): those describe the device, not a
// misuse, and are not counted as warnings. "Opaque presentation unsupported" is logged at every
// swapchain creation on such a driver, so it is counted apart: the tour's per-step lines show it as
// SDL's swapchain creations (a proxy; zero on a driver that supports opaque presentation).
std::atomic<int> g_gpuWarnings{0};
std::atomic<std::uint64_t> g_swapchainNotices{0};
bool isDriverNotice(std::string_view m) {
    return m.starts_with("VK_EXT_debug_utils is not supported") || m.starts_with("Out of BAR memory") ||
           m.starts_with("Opaque presentation unsupported");
}
void SDLCALL countGpuWarnings(void*, int category, SDL_LogPriority priority, const char* message) {
    if (category == SDL_LOG_CATEGORY_GPU && priority >= SDL_LOG_PRIORITY_WARN) {
        const std::string_view m = message ? message : "";
        if (m.starts_with("Opaque presentation unsupported")) ++g_swapchainNotices;
        if (!isDriverNotice(m)) ++g_gpuWarnings;
    }
    SDL_GetDefaultLogOutputFunction()(nullptr, category, priority, message);
}

std::string focusName(const wb::Window& w) {
    const wb::Widget* f = w.focusedWidget();
    if (!f) return "none";
    std::string name(f->typeName());
    if (!f->tag().empty()) name += "." + std::string(f->tag());
    return name;
}

bool gpuRequired() {
    const char* require = SDL_getenv("WB_REQUIRE_GPU");
    return require && *require;
}

// The renderer's running totals that the tour's lines and checks need.
struct GpuCounts {
    std::uint64_t layerPasses = 0, blurPasses = 0, backdropCaptures = 0, layerTexturesLive = 0;
    std::uint64_t imagesCreated = 0;  // WidgetBox's textures (Vulkan)
};

GpuCounts gpuCounts(wb::App& app) {
#if WB_GAME_UI_VULKAN
    if (const wb::vulkan::Renderer* r = wb::vulkan::rendererOf(app)) {
        const auto& s = r->stats();
        return {s.layerPasses, s.blurPasses, s.backdropCaptures, s.layerTexturesLive, s.imagesCreated};
    }
#endif
    if (const wb::sdl3::Renderer* r = app.renderer()) {
        const auto& s = r->stats();
        return {s.layerPasses, s.blurPasses, s.backdropCaptures, s.layerTexturesLive, 0};
    }
    return {};
}

// The game on `app`, until it ends. `view` is what the App's renderer draws under the UI.
int play(wb::App& app, const Options& o, GameWorld& world, SceneView& view) {
    wb::Context& ctx = app.context();
    wb::Window& main = app.window();
    const char* rendererName = app.renderer() ? "sdl3" : "headless";
#if WB_GAME_UI_VULKAN
    if (wb::vulkan::presenterOf(app)) rendererName = "vulkan";
#endif
    const bool onGpu = std::string_view(rendererName) != "headless";
    // Whether the renderer refused the last frame: an error, unlike a frame the window had no image for.
    const auto frameRefused = [&] {
#if WB_GAME_UI_VULKAN
        if (const wb::vulkan::Presenter* p = wb::vulkan::presenterOf(app))
            return p->status(main.id()) == wb::vulkan::Presenter::Status::Failed;
#endif
        return app.renderer() && app.renderer()->consecutiveFrameFailures() != 0;
    };
    bool refused = false;  // any frame of the run

    GameUi ui(ctx, main, world, GameUiOptions{.tour = o.tour});
    app.loadTheme("game_ui.wbtheme");  // after GameUi, which names the theme's textures

#if WB_GAME_UI_VULKAN
    // The swapchains made by the last step, and those of them just like the one before (DrawnFrames).
    std::uint64_t swapchainsSeen = 0, swapchainsRemade = 0;
    bool newSurface = true;  // the next swapchain is the first on its surface: like the one before or not
#endif

    // The lifecycle as the App applied it.
    std::uint64_t suspends = 0, resumes = 0;
    std::string lastResumed;  // "screen=<s> focus=<w>" of the last resume
    std::optional<std::uint64_t> drawnAtResume;  // the scenes drawn by then, until one more is
    const auto where = [&] { return std::string("screen=") + screenName(ui.top()) + " focus=" + focusName(main); };
    app.setLifecycleHandler([&](wb::Lifecycle event) {
        if (event == wb::Lifecycle::DidEnterBackground) {
            ++suspends;
            SDL_Log("game-ui suspended screen=%s", screenName(ui.top()));
        } else if (event == wb::Lifecycle::WillEnterForeground) {
            ++resumes;
#if WB_GAME_UI_VULKAN
            newSurface = true;  // Android's
#endif
            drawnAtResume = view.drawn;
            lastResumed = where();
            SDL_Log("game-ui resumed %s", lastResumed.c_str());
        } else if (event == wb::Lifecycle::DeviceReset && o.exitAfter) {
            throw std::runtime_error("the GPU device was lost during the run");
        }
    });
    // What the tour's lifecycle step expects the resume to log, and the counts before it.
    std::string expectResumed;
    std::uint64_t suspendsBefore = 0, resumesBefore = 0, imagesBefore = 0;

    // The renderer's work in the last frame that reached the window.
    GpuCounts countsBefore = gpuCounts(app), lastFrame{};
    DrawnFrames drawn;
    std::optional<Tour> tour;
    if (o.tour) {
        TourHost host{.ctx = ctx, .main = main, .ui = ui, .world = world, .renderer = rendererName};
        host.rayPointer = [&](wb::Vec2 p, bool down, bool up) {
            if (routeTerminalRay(ui, world, p, main.layoutSize(), main.layoutSize(), down, up)) return;
            const auto a = down ? wb::PointerAction::Down : up ? wb::PointerAction::Up : wb::PointerAction::Move;
            ctx.queueEvent(main.id(), wb::PointerEvent{a, wb::PointerType::Mouse, p, 0, 0});
        };
        if (onGpu) {
            host.windowPixels = [&] {
                int w = 0, h = 0;
                SDL_GetWindowSizeInPixels(app.platform().sdlWindow(main.id()), &w, &h);
                return wb::Size{static_cast<float>(w), static_cast<float>(h)};
            };
            host.sceneImage = [&] { return wb::Size{static_cast<float>(view.width), static_cast<float>(view.height)}; };
            host.sceneSizes = [&] { return SceneSizes{view.sizes, view.resizes}; };
            host.terminalSample = [&] { return TerminalSample{view.drawn, view.terminalSampled, view.terminalPixels}; };
            host.lifecycleBegin = [&](bool inject) {
                expectResumed = where();
                suspendsBefore = suspends;
                resumesBefore = resumes;
                imagesBefore = gpuCounts(app).imagesCreated;
                if (!inject) return;  // Android: the device's HOME and return
                // As a phone's HOME and return, both in one event pump.
                SDL_Event ev{};
                ev.type = SDL_EVENT_DID_ENTER_BACKGROUND;
                SDL_PushEvent(&ev);
                ev.type = SDL_EVENT_WILL_ENTER_FOREGROUND;
                SDL_PushEvent(&ev);
            };
            host.lifecycleCheck = [&]() -> std::string {
                if (suspends != suspendsBefore + 1 || resumes != resumesBefore + 1)
                    return "suspended " + std::to_string(suspends - suspendsBefore) + " and resumed " +
                           std::to_string(resumes - resumesBefore) + " times (want 1 and 1)";
                if (app.suspended() || ctx.suspended()) return "still suspended";
                bool paused = app.renderer() && app.renderer()->paused();
#if WB_GAME_UI_VULKAN
                if (const wb::vulkan::Presenter* p = wb::vulkan::presenterOf(app)) paused = p->paused();
#endif
                if (paused) return "the renderer is still paused";
                if (lastResumed != expectResumed) return "resumed '" + lastResumed + "', want '" + expectResumed + "'";
                if (const std::uint64_t made = gpuCounts(app).imagesCreated - imagesBefore; made != 0)
                    return "the resume re-created " + std::to_string(made) + " WidgetBox textures";
                return "";
            };
            host.resumes = [&] { return resumes; };
            host.onStep = [&](const char* step) -> std::string {
                SDL_Log("game-ui gpu step=%s layer-passes=%llu blur-passes=%llu backdrop-captures=%llu "
                        "layer-textures-live=%llu (last frame)",
                        step, static_cast<unsigned long long>(lastFrame.layerPasses),
                        static_cast<unsigned long long>(lastFrame.blurPasses),
                        static_cast<unsigned long long>(lastFrame.backdropCaptures),
                        static_cast<unsigned long long>(gpuCounts(app).layerTexturesLive));
                if (std::string_view(step) == "pause" && lastFrame.backdropCaptures == 0)
                    return "the pause menu's backdrop captured nothing on the GPU";
#if WB_GAME_UI_VULKAN
                if (const wb::vulkan::Presenter* p = wb::vulkan::presenterOf(app))
                    return drawn.endStep(step, p->stats().swapchainsCreated, "swapchain-creations",
                                         swapchainsRemade);
#endif
                // The swapchain-creation count is SDL's notice, a proxy: logged, not checked.
                return drawn.endStep(step, g_swapchainNotices.load(), "sdl-swapchain-notices");
            };
        }
        tour.emplace(std::move(host));
    }

    app.setEventFilter([&](const SDL_Event& e) {
        return routeTerminalEvent(ui, world, e, app.platform().sdlWindow(main.id()), main.layoutSize());
    });

    std::optional<std::uint64_t> framesSeen;  // of App::frameCount, at the last step
    std::uint64_t scenesSeen = 0;
#if WB_GAME_UI_VULKAN
    VkExtent2D loggedExtent{};
    VkSurfaceTransformFlagBitsKHR loggedTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
#endif
    app.setUpdateHandler([&](double dt) {
        // The App also steps without drawing (an event came before the next frame was due). The tour
        // counts frames, and --exit runs step a fixed time per frame, the same on every machine.
        const std::uint64_t frames = app.frameCount();
        const bool newFrame = framesSeen != frames;
        if (newFrame && framesSeen && onGpu) {
            const bool failed = frameRefused();
            refused = refused || failed;
            const bool reached = view.drawn != scenesSeen && !failed;
            const GpuCounts now = gpuCounts(app);
            if (reached) {
                lastFrame.layerPasses = now.layerPasses - countsBefore.layerPasses;
                lastFrame.blurPasses = now.blurPasses - countsBefore.blurPasses;
                lastFrame.backdropCaptures = now.backdropCaptures - countsBefore.backdropCaptures;
                // The resume may have come after this frame (SDL's events are read between the two).
                if (drawnAtResume && view.drawn > *drawnAtResume) {
                    drawnAtResume.reset();
                    SDL_Log("game-ui frame-after-resume");
                }
            }
            countsBefore = now;
            scenesSeen = view.drawn;
            drawn.frame(reached);
        }
        framesSeen = frames;
#if WB_GAME_UI_VULKAN
        // For the smoke script and a check on a phone: how the picture is turned, when that or its size changes.
        // The swapchains made since the last step, all in the frame between, are taken together with it.
        const wb::vulkan::Presenter* presenter = wb::vulkan::presenterOf(app);
        const std::uint64_t made = presenter ? presenter->stats().swapchainsCreated : 0;
        if (!presenter || !presenter->target()) {
            newSurface = true;
        } else {
            const VkExtent2D extent = presenter->extent();
            const VkSurfaceTransformFlagBitsKHR t = presenter->transform();
            if (extent.width != loggedExtent.width || extent.height != loggedExtent.height || t != loggedTransform) {
                loggedExtent = extent;
                loggedTransform = t;
                SDL_Log("game-ui swapchain extent=%ux%u transform=%s", extent.width, extent.height,
                        t == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR    ? "ROTATE_90"
                        : t == VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR ? "ROTATE_180"
                        : t == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR ? "ROTATE_270"
                                                                       : "IDENTITY");
            } else if (!newSurface) {
                swapchainsRemade += made - swapchainsSeen;
            }
            newSurface = false;
        }
        swapchainsSeen = made;
#endif
        if (o.frames && frames >= o.frames) {
            app.quit(ui.exitCode());
            return;
        }
        if (newFrame && tour) {
            tour->frame();
            if (tour->done() && (o.exitAfter || tour->failed())) {
                app.quit(ui.exitCode());
                return;
            }
        }
        if (!o.exitAfter) ui.update(static_cast<float>(dt));
        else if (newFrame) ui.update(kFixedDt);
        if (ui.finished()) app.quit(ui.exitCode());

        // The terminal of the current session, drawn into its texture before the scene.
        HudScreen* hud = ui.hud();
        view.terminal.reset();
        if (!hud) return;
        view.terminal = hud->terminal().window().id();
        if (app.renderer()) app.renderer()->setWorldScreen(hud->terminal());
#if WB_GAME_UI_VULKAN
        if (wb::vulkan::Presenter* p = wb::vulkan::presenterOf(app)) p->setWorldScreen(hud->terminal());
#endif
    });
    app.setContinuous(true);
    const int code = app.run();

    if (tour && tour->failed()) return 1;
    if (tour && o.exitAfter && !tour->done()) {
        SDL_Log("game-ui-check-failed tour the frame limit came before the tour's end");
        return 1;
    }
    if (o.exitAfter && refused) {
        SDL_Log("game-ui-check-failed gpu a frame was refused");
        return 1;
    }
    // Single frames may miss the window, and the first comes while it is still hidden. (The tour
    // checks this for each step.)
    if (o.exitAfter && !tour && onGpu && view.drawn < app.frameCount() / 2) {
        SDL_Log("game-ui-check-failed gpu %llu of %llu frames reached the window",
                static_cast<unsigned long long>(view.drawn), static_cast<unsigned long long>(app.frameCount()));
        return 1;
    }
    return code;
}

}  // namespace

int run(const Options& o) {
    std::atomic<int> validationMessages{0};
    wb::AppOptions options{
        .title = "WidgetBox game UI",
        .size{static_cast<float>(kWindowW), static_cast<float>(kWindowH)},
        .headless = o.headless,
        // The tour waits by frames for what the UI animates in real time.
        .frameLimit = o.tour ? 60.0 : 0.0,
        .keepAwake = true,
    };
    if (o.vulkan && !o.headless) {
#if WB_GAME_UI_VULKAN
        options.title += " (Vulkan)";
        // Where the layer is installed; every message fails an --exit run.
        options.renderer = wb::vulkan::appRenderer(
            {.validation = true,
             .framesInFlight = kFramesInFlight,
             .onMessage = [&validationMessages](wb::vulkan::MessageSeverity, std::string_view text) {
                 ++validationMessages;
                 SDL_Log("game-ui validation: %.*s", static_cast<int>(text.size()), text.data());
             }});
#else
        SDL_Log("game-ui no-vulkan (built without widgetbox::app_vulkan)");
        return 77;
#endif
    } else if (o.exitAfter && !o.headless) {
        SDL_SetLogOutputFunction(&countGpuWarnings, nullptr);
        SDL_SetLogPriority(SDL_LOG_CATEGORY_GPU, SDL_LOG_PRIORITY_WARN);
    }

    // The scene draws them until the App is gone.
    GameWorld world;
    SceneView view(world);
    std::unique_ptr<wb::App> app;
    try {
        app = std::make_unique<wb::App>(options);
#if WB_GAME_UI_VULKAN
    } catch (const wb::vulkan::Unavailable& e) {
        SDL_Log("game-ui no-vulkan (%s)", e.what());
        return gpuRequired() ? 1 : 77;
#endif
    } catch (const std::runtime_error& e) {
        if (o.headless || o.vulkan) throw;
        SDL_Log("game-ui no-gpu (%s)", e.what());
        if (gpuRequired()) return 1;
        if (o.exitAfter) return 77;
        Options headless = o;
        headless.headless = true;
        return run(headless);
    }

    if (app->renderer()) setSceneSdl3(*app->renderer(), app->window().id(), view);
#if WB_GAME_UI_VULKAN
    if (wb::vulkan::Presenter* presenter = wb::vulkan::presenterOf(*app)) {
        const wb::vulkan::Device& device = *wb::vulkan::deviceOf(*app);
        SDL_Log("game-ui vulkan device=%.*s dynamic-rendering=%d validation=%d",
                static_cast<int>(device.deviceName().size()), device.deviceName().data(),
                device.dynamicRendering() ? 1 : 0, device.validationActive() ? 1 : 0);
        setSceneVulkan(*wb::vulkan::deviceOf(*app), *presenter, app->window().id(), kFramesInFlight, view);
    }
#endif
    const int code = play(*app, o, world, view);
    app.reset();  // what it reports while it goes counts too
    if (!o.exitAfter || code != 0) return code;
    if (const int m = validationMessages.load(); m != 0) {
        SDL_Log("game-ui-check-failed vulkan %d validation messages", m);
        return 1;
    }
    if (const int m = g_gpuWarnings.load(); m != 0) {
        SDL_Log("game-ui-check-failed gpu %d SDL_GPU warnings", m);
        return 1;
    }
    return 0;
}

}  // namespace game::host
