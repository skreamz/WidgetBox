// The SDL3 host: it owns its window, an SDL_GPUDevice and the loop. Each frame it draws the
// example's own 3D scene, and a borrowing wb::sdl3::Renderer draws the UI over it in the same
// command buffer (docs/guides/embedding-sdl3.md section 2; decisions, "The frame on each host"):
//   1. GameUi::update(dt), Context::update(dt), Context::prepareFrame() (every texture the frame
//      needs exists before the command buffer does; so do the scene's images, resized here).
//   2. Acquire the command buffer (and the swapchain texture).
//   3. The terminal pass: setTarget(terminal window, {terminal texture, clear = true}).
//   4. The scene pass into sceneColor, which samples the terminal texture. WidgetBox renders the
//      terminal in render() below, after this pass, so the quad shows last frame's terminal: a
//      one-frame lag, the usual shape for in-world screens.
//   5. A blit of sceneColor to the swapchain.
//   6. setTarget(main window, {swapchain, clear = false, sceneTexture = sceneColor}): the pause
//      menu's backdrop blur samples the scene.
//   7. Context::render(), then submit.
// Under the offscreen video driver (the smoke test) the window cannot be claimed, so the frame
// goes into an offscreen texture of the window's pixel size instead, on the same real device.
//
// Input: SDL events go through Platform::processEvent, except a mouse or finger event whose ray
// meets the in-world terminal (routeTerminalRay), which the terminal takes. Lifecycle: an
// SDL_AddEventWatch records background and foreground (and pauses the renderer at once); the loop
// applies Context::suspend() and resume() and logs "game-ui resumed screen=<s> focus=<w>".
//
// The native module (docs/guides/mobile.md section 17), attached through sdl3::NativeLink and
// polled every iteration, the suspended ones included: the system text size and reduced motion,
// the phone keyboard and, on Android, the display density as the window's scale (a display-size
// change re-scales the UI) and an activity re-creation the host is kept through: it waits inside
// the poll while Android replaces the activity; the poll that re-attached draws no frame (logs
// "game-ui activity re-created"), and the next frame claims the window again, on the new surface
// ("game-ui frame-after-recreation" once it is drawn).
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <SDL3/SDL.h>

#include <widgetbox/sdl3.hpp>
#if WB_SDL3_HAS_NATIVE
#include <widgetbox/native.hpp>
#endif
#if WB_SDL3_HAS_TEXT
#include <widgetbox/text.hpp>
#endif

#include "core/game_ui.hpp"
#include "core/scene.hpp"
#include "core/screens/hud_screen.hpp"
#include "core/screens/settings_screen.hpp"
#include "core/world.hpp"
#include "host/options.hpp"
#include "host/scene_sdl3.hpp"
#include "host/tour.hpp"

namespace game::host {

namespace {

constexpr SDL_GPUTextureFormat kRgba8 = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
constexpr SDL_GPUShaderFormat kShaderFormats =
    SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_MSL;

// SDL_GPU messages at WARN or above (the renderer's "texture created while the host's command
// buffer is open" among them), counted for --exit runs and forwarded to SDL's default output.
// SDL's Vulkan backend also warns about what the driver lacks, at device and swapchain creation
// (the Android emulator's SwiftShader logs all three): those describe the device, not a misuse,
// and are not counted as warnings. "Opaque presentation unsupported" is logged at every swapchain
// creation on such a driver, so it is counted apart: the tour's per-step lines show it as SDL's
// swapchain creations (a proxy; zero on a driver that supports opaque presentation).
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

SDL_GPUTexture* makeTarget(SDL_GPUDevice* device, std::uint32_t w, std::uint32_t h) {
    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = kRgba8;
    ti.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    ti.width = w;
    ti.height = h;
    ti.layer_count_or_depth = 1;
    ti.num_levels = 1;
    return SDL_CreateGPUTexture(device, &ti);
}

// The lifecycle seen by the event watch (any thread), applied by the loop. The events are
// counted, never coalesced: on Android (SDL_ANDROID_BLOCK_ON_PAUSE) one event pump raises
// DID_ENTER_BACKGROUND, blocks, then raises WILL_ENTER_FOREGROUND, so both reach the watch before
// the loop looks; it then suspends and resumes in turn.
struct Lifecycle {
    std::atomic<int> backgrounds{0}, foregrounds{0};
    // Whether the newest event was DID_ENTER_BACKGROUND.
    std::atomic<bool> inBackground{false};
    std::atomic<wb::sdl3::Renderer*> renderer{nullptr};
    SDL_GPUDevice* device = nullptr;
    SDL_ThreadID owner = 0;  // the thread that owns the device and runs the loop
};

bool SDLCALL lifecycleWatch(void* userdata, SDL_Event* e) {
    auto* life = static_cast<Lifecycle*>(userdata);
    if (e->type == SDL_EVENT_DID_ENTER_BACKGROUND) {
        // Before the watch returns (iOS kills an app that submits GPU work after it): no new
        // WidgetBox frame, and on the device's thread the GPU's work so far finished.
        if (wb::sdl3::Renderer* r = life->renderer.load()) r->setPaused(true);
        if (life->device && SDL_GetCurrentThreadID() == life->owner) SDL_WaitForGPUIdle(life->device);
        life->inBackground = true;
        ++life->backgrounds;
    } else if (e->type == SDL_EVENT_WILL_ENTER_FOREGROUND) {
        life->inBackground = false;
        ++life->foregrounds;
    }
    return true;
}

// Everything the host owns, released after every WidgetBox object (declared first), on the
// normal path and when something throws.
struct Host {
    SDL_Window* window = nullptr;
    SDL_GPUDevice* device = nullptr;
    bool claimed = false;
    SDL_GPUTexture* offscreen = nullptr;  // the window's target when it cannot be claimed
    std::uint32_t offscreenW = 0, offscreenH = 0;
    SDL_GPUTexture* terminal = nullptr;
    std::uint32_t terminalW = 0, terminalH = 0;
    std::unique_ptr<SceneRendererSdl3> scene;
    Lifecycle life;
    bool watching = false;

    Host() = default;
    Host(const Host&) = delete;
    Host& operator=(const Host&) = delete;
    ~Host() {
        if (watching) SDL_RemoveEventWatch(&lifecycleWatch, &life);
        if (device) {
            SDL_WaitForGPUIdle(device);
            scene.reset();
            if (offscreen) SDL_ReleaseGPUTexture(device, offscreen);
            if (terminal) SDL_ReleaseGPUTexture(device, terminal);
            if (claimed) SDL_ReleaseWindowFromGPUDevice(device, window);
            SDL_DestroyGPUDevice(device);
        }
        if (window) SDL_DestroyWindow(window);
        SDL_Quit();
    }
};

// One frame's command buffer: cancelled if the frame throws before submit(), or submitted once a
// swapchain texture was acquired on it (SDL cannot cancel those).
class FrameCommands {
public:
    explicit FrameCommands(SDL_GPUDevice* device) : cmd_(SDL_AcquireGPUCommandBuffer(device)) {
        if (!cmd_) throw std::runtime_error(SDL_GetError());
    }
    ~FrameCommands() {
        if (!cmd_) return;
        if (swapchainAcquired_) SDL_SubmitGPUCommandBuffer(cmd_);
        else SDL_CancelGPUCommandBuffer(cmd_);
    }
    FrameCommands(const FrameCommands&) = delete;
    FrameCommands& operator=(const FrameCommands&) = delete;
    SDL_GPUCommandBuffer* get() const { return cmd_; }
    bool acquireSwapchain(SDL_Window* w, SDL_GPUTexture** tex, Uint32* width, Uint32* height) {
        const bool ok = SDL_WaitAndAcquireGPUSwapchainTexture(cmd_, w, tex, width, height);
        if (ok && *tex) swapchainAcquired_ = true;
        return ok;
    }
    void submit() {
        if (!SDL_SubmitGPUCommandBuffer(std::exchange(cmd_, nullptr))) throw std::runtime_error(SDL_GetError());
    }

private:
    SDL_GPUCommandBuffer* cmd_;
    bool swapchainAcquired_ = false;
};

std::string focusName(const wb::Window& w) {
    const wb::Widget* f = w.focusedWidget();
    if (!f) return "none";
    std::string name(f->typeName());
    if (!f->tag().empty()) name += "." + std::string(f->tag());
    return name;
}

wb::Size pixelSizeOf(SDL_Window* w) {
    int pw = 0, ph = 0;
    if (!SDL_GetWindowSizeInPixels(w, &pw, &ph)) return {};
    return {static_cast<float>(pw), static_cast<float>(ph)};
}

// SDL_GPU asks for four optional device features by default (clip distances, depth clamping,
// indirect draws' first instance, anisotropy) and refuses a GPU without any one of them: Mali
// GPUs have no clip distances. WidgetBox's renderer uses none of them, so a host can opt out.
SDL_GPUDevice* createGpuDevice(SDL_GPUShaderFormat formats) {
    const SDL_PropertiesID props = SDL_CreateProperties();
    if (props == 0) return nullptr;
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, (formats & SDL_GPU_SHADERFORMAT_SPIRV) != 0);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_DXIL_BOOLEAN, (formats & SDL_GPU_SHADERFORMAT_DXIL) != 0);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_MSL_BOOLEAN, (formats & SDL_GPU_SHADERFORMAT_MSL) != 0);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, false);  // SDL's default is true
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN, false);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN, false);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN, false);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_ANISOTROPY_BOOLEAN, false);
    SDL_GPUDevice* device = SDL_CreateGPUDeviceWithProperties(props);
    SDL_DestroyProperties(props);
    return device;
}

}  // namespace

int runSdl3(const Options& o) {
    std::optional<Host> hostStore;
    hostStore.emplace();
    Host& host = *hostStore;
    if (o.exitAfter) SDL_SetLogOutputFunction(&countGpuWarnings, nullptr);
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) throw std::runtime_error(std::string("SDL_Init: ") + SDL_GetError());
    if (o.exitAfter) SDL_SetLogPriority(SDL_LOG_CATEGORY_GPU, SDL_LOG_PRIORITY_WARN);
    host.window = SDL_CreateWindow("WidgetBox game UI", kWindowW, kWindowH,
                                   SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!host.window) throw std::runtime_error(std::string("SDL_CreateWindow: ") + SDL_GetError());
    host.device = createGpuDevice(kShaderFormats);
    if (!host.device) {
        SDL_Log("game-ui no-gpu (%s)", SDL_GetError());
        const char* require = SDL_getenv("WB_REQUIRE_GPU");
        if (require && *require) return 1;
        if (o.exitAfter) return 77;
        hostStore.reset();  // SDL_Quit before the headless run
        return runHeadless(o);
    }
    host.claimed = SDL_ClaimWindowForGPUDevice(host.device, host.window);
    if (!host.claimed) SDL_Log("game-ui: the window cannot be claimed (%s); drawing offscreen", SDL_GetError());
    const SDL_GPUTextureFormat swapFormat =
        host.claimed ? SDL_GetGPUSwapchainTextureFormat(host.device, host.window) : kRgba8;

    const GameWorld meshWorld;
    const SceneMesh mesh = buildSceneMesh(meshWorld);
    host.scene = SceneRendererSdl3::create(host.device, swapFormat, mesh);
    if (!host.scene) throw std::runtime_error("the scene renderer could not be created");

    // Destroyed in reverse: the GameUi, the Context, then the renderer and the platform (whose
    // callbacks capture nothing), then ~Host.
    std::unique_ptr<wb::sdl3::Renderer> renderer = wb::sdl3::Renderer::createBorrowing(host.device);
    if (!renderer) {
        SDL_Log("game-ui no-gpu (the UI renderer: %s)", SDL_GetError());
        return o.exitAfter ? 77 : 1;
    }
    host.life.renderer = renderer.get();
    // The watch outlives the renderer (~Host removes it): it forgets the renderer first.
    struct ForgetRenderer {
        Lifecycle& life;
        ~ForgetRenderer() { life.renderer = nullptr; }
    } forgetRenderer{host.life};
    wb::sdl3::Platform platform;
    // The host applies the lifecycle itself (below).
    platform.setManageLifecycle(false);
    host.life.device = host.device;
    host.life.owner = SDL_GetCurrentThreadID();
    host.watching = SDL_AddEventWatch(&lifecycleWatch, &host.life);

    wb::Context ctx;
    wb::Window& main = ctx.createWindow({.title = "WidgetBox game UI", .size{kWindowW, kWindowH}});
    platform.attachWindow(main, host.window);
    ctx.setPlatform(&platform);
    ctx.setRenderer(renderer.get());
    ctx.setWakeHook(platform.wakeHook());
#if WB_SDL3_HAS_TEXT
    wb::text::install(ctx);
#endif
    platform.syncWindows(ctx);
#if WB_SDL3_HAS_NATIVE
    // After the Context (destroyed before it), before the window goes (~Host); ~NativeLink
    // detaches the window first.
    wb::native::Platform native(ctx);
    native.setWake(platform.wakeHook());
    wb::sdl3::NativeLink nativeLink(ctx, platform, native);
    nativeLink.attach(main);
    native.refresh();
    nativeLink.poll();
#endif

    GameWorld world;
    std::string themeText;
    GameUiOptions uiOptions{.tour = o.tour};
    setTheme(uiOptions, themeText);
    GameUi ui(ctx, main, world, uiOptions);

    bool running = true;
    platform.setCloseRequestHandler([&running](wb::WindowId) { running = false; });

    // The GPU counters of the last frame drawn, for the tour's lines and the pause check.
    wb::sdl3::Renderer::Stats statsBefore = renderer->stats(), lastFrame{};
    const auto rayAt = [&](wb::Vec2 p, wb::Size viewport, bool down, bool up) {
        return routeTerminalRay(ui, world, p, viewport, main.layoutSize(), down, up);
    };

    // The lifecycle as the loop applied it.
    bool suspended = false;
    std::uint64_t suspends = 0, resumes = 0;
    std::string lastResumed;  // "screen=<s> focus=<w>" of the last resume
    Uint64 last = SDL_GetTicksNS();
    const auto suspendNow = [&] {
        renderer->setPaused(true);
        ctx.suspend();
        suspended = true;
        ++suspends;
        SDL_Log("game-ui suspended screen=%s", screenName(ui.top()));
    };
    const auto resumeNow = [&] {
        ctx.resume();
        suspended = false;
        ++resumes;
        last = SDL_GetTicksNS();  // GameUi clamps dt too (GameWorld::kMaxDt)
        lastResumed = std::string("screen=") + screenName(ui.top()) + " focus=" + focusName(main);
        SDL_Log("game-ui resumed %s", lastResumed.c_str());
    };
    // The tour's lifecycle check: what it expects the resume to log, and the counts before.
    std::string expectResumed;
    std::uint64_t suspendsBefore = 0, resumesBefore = 0;

    DrawnFrames drawn;
    std::optional<Tour> tour;
    if (o.tour) {
        tour.emplace(TourHost{
            .ctx = ctx,
            .main = main,
            .ui = ui,
            .world = world,
            .renderer = "sdl3",
            .rayPointer =
                [&](wb::Vec2 p, bool down, bool up) {
                    if (rayAt(p, main.layoutSize(), down, up)) return;
                    const auto a = down ? wb::PointerAction::Down : up ? wb::PointerAction::Up : wb::PointerAction::Move;
                    ctx.queueEvent(main.id(), wb::PointerEvent{a, wb::PointerType::Mouse, p, 0, 0});
                },
            .windowPixels = [&host] { return pixelSizeOf(host.window); },
            .sceneImage =
                [&host] {
                    return wb::Size{static_cast<float>(host.scene->width()), static_cast<float>(host.scene->height())};
                },
            .sceneRecreations = [&host] { return host.scene->recreations(); },
            .lifecycleBegin =
                [&](bool inject) {
                    expectResumed = std::string("screen=") + screenName(ui.top()) + " focus=" + focusName(main);
                    suspendsBefore = suspends;
                    resumesBefore = resumes;
                    if (!inject) return;  // Android: the device's HOME and return
                    // Through SDL's queue, so the host's own watch sees the pair, as from a phone's
                    // HOME and return (both before the loop applies them).
                    SDL_Event ev{};
                    ev.type = SDL_EVENT_DID_ENTER_BACKGROUND;
                    SDL_PushEvent(&ev);
                    ev.type = SDL_EVENT_WILL_ENTER_FOREGROUND;
                    SDL_PushEvent(&ev);
                },
            .lifecycleCheck =
                [&]() -> std::string {
                    if (suspends != suspendsBefore + 1 || resumes != resumesBefore + 1)
                        return "suspended " + std::to_string(suspends - suspendsBefore) + " and resumed " +
                               std::to_string(resumes - resumesBefore) + " times (want 1 and 1)";
                    if (suspended || ctx.suspended()) return "still suspended";
                    if (renderer->paused()) return "the renderer is still paused";
                    if (lastResumed != expectResumed)
                        return "resumed '" + lastResumed + "', want '" + expectResumed + "'";
                    return "";
                },
            .resumes = [&resumes] { return resumes; },
            .onStep =
                [&](const char* step) -> std::string {
                    SDL_Log("game-ui gpu step=%s layer-passes=%llu blur-passes=%llu backdrop-captures=%llu "
                            "layer-textures-live=%llu (last frame)",
                            step, static_cast<unsigned long long>(lastFrame.layerPasses),
                            static_cast<unsigned long long>(lastFrame.blurPasses),
                            static_cast<unsigned long long>(lastFrame.backdropCaptures),
                            static_cast<unsigned long long>(renderer->stats().layerTexturesLive));
                    if (std::string_view(step) == "pause" && lastFrame.backdropCaptures == 0)
                        return "the pause menu's backdrop captured nothing on the GPU";
                    // The swapchain-creation count is SDL's notice, a proxy: logged, not checked.
                    return drawn.endStep(step, g_swapchainNotices.load(), "sdl-swapchain-notices", false);
                },
        });
    }

    SceneFrame frame;
    bool loggedAcquireFailure = false;
    // Set when an acquire reported VK_ERROR_SURFACE_LOST_KHR: the next frame releases the window
    // and claims it again (a new surface and swapchain).
    bool reclaimWindow = false;
    bool recreated = false;  // Android: an activity re-creation, until a frame is drawn after it
    for (std::uint64_t n = 0; running && !ui.finished();) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) running = false;
#if WB_SDL3_HAS_NATIVE
            nativeLink.processEvent(e);  // the native settings, re-read on focus (the foreground: the link)
#endif
            // The host's ray input on the in-world terminal, per pointer (mouse or finger).
            if (routeTerminalEvent(ui, world, e, host.window, main.layoutSize())) continue;
            platform.processEvent(ctx, e);
        }
#if WB_SDL3_HAS_NATIVE
        // Before the suspended check below: Android asks a host in the background to wait for an
        // activity re-creation too. After one, no frame in this iteration (NativeLink::Polled),
        // and the window has a new surface: claimed again before the next frame.
        const wb::sdl3::NativeLink::Polled polled = nativeLink.poll();
        if (polled.lifecycleMissed) {
            // SDL gave this re-creation no background or foreground (a resume reached SDL first):
            // the same suspend and resume as for a pair the watch saw, below.
            SDL_Log("game-ui re-creation without lifecycle events: applying background and foreground");
            ++host.life.backgrounds;
            ++host.life.foregrounds;
        }
        if (polled.reattached) {
            SDL_Log("game-ui activity re-created");
            reclaimWindow = recreated = true;
            continue;
        }
#endif
        // The lifecycle the watch recorded, in order: a background then a foreground seen in one
        // drain suspends, then resumes. The newest event decides where the loop ends up.
        const int backgrounds = host.life.backgrounds.exchange(0);
        const int foregrounds = host.life.foregrounds.exchange(0);
        if (backgrounds > 0 || foregrounds > 0) {
            if (backgrounds > 0 && !suspended) suspendNow();
            if (foregrounds > 0 && suspended) resumeNow();
            if (host.life.inBackground) {
                if (!suspended) suspendNow();
            } else {
                renderer->setPaused(false);  // the watch paused it; the foreground always unpauses
            }
        }
        if (suspended || renderer->paused()) {
            SDL_WaitEventTimeout(nullptr, 100);
            continue;
        }
        if (o.frames && n >= o.frames) break;
        if (tour) {
            tour->frame();
            if (tour->done() && (o.exitAfter || tour->failed())) break;
        }

        platform.syncWindows(ctx);
        const Uint64 now = SDL_GetTicksNS();
        // Smoke runs (--exit) step a fixed 1/60 s, so they are the same on every machine.
        const float dt = o.exitAfter ? kFixedDt : static_cast<float>(static_cast<double>(now - last) / 1e9);
        last = now;
        ui.update(dt);
        ctx.update(dt);
        ctx.prepareFrame();

        // The images whose size follows the window, before the command buffer exists.
        const wb::Size px = pixelSizeOf(host.window);
        const auto pw = static_cast<std::uint32_t>(px.w), ph = static_cast<std::uint32_t>(px.h);
        host.scene->resize(pw, ph);
        if (!host.claimed && (pw != host.offscreenW || ph != host.offscreenH) && pw && ph) {
            if (host.offscreen) SDL_ReleaseGPUTexture(host.device, host.offscreen);
            host.offscreen = makeTarget(host.device, pw, ph);
            host.offscreenW = host.offscreen ? pw : 0;
            host.offscreenH = host.offscreen ? ph : 0;
        }
        HudScreen* hud = ui.hud();
        bool terminalFresh = false;  // created this frame: nothing rendered into it yet
        if (hud) {
            const wb::Size tp = hud->terminal().pixelSize();
            const auto tw = static_cast<std::uint32_t>(tp.w), th = static_cast<std::uint32_t>(tp.h);
            if ((tw != host.terminalW || th != host.terminalH) && tw && th) {
                if (host.terminal) SDL_ReleaseGPUTexture(host.device, host.terminal);
                host.terminal = makeTarget(host.device, tw, th);
                host.terminalW = host.terminal ? tw : 0;
                host.terminalH = host.terminal ? th : 0;
                hud->terminal().invalidateRender();
                terminalFresh = true;
            }
        }
        frame.build(world, mesh, {static_cast<float>(host.scene->width()), static_cast<float>(host.scene->height())});

        // SDL 3.4 re-creates its VkSurfaceKHR only after an acquire or a present reports the
        // surface lost, not when the swapchain's re-creation does (its present-mode query): after
        // Android destroys the surface around a return from HOME, every later acquire then fails
        // on the dead surface and nothing is drawn again (seen on the emulator). Releasing and
        // claiming the window again, before this frame's command buffer, gives SDL a new surface.
        if (std::exchange(reclaimWindow, false) && host.claimed) {
            SDL_WaitForGPUIdle(host.device);
            SDL_ReleaseWindowFromGPUDevice(host.device, host.window);
            host.claimed = SDL_ClaimWindowForGPUDevice(host.device, host.window);
            if (!host.claimed)
                throw std::runtime_error(std::string("claiming the window again failed: ") + SDL_GetError());
            if (SDL_GetGPUSwapchainTextureFormat(host.device, host.window) != swapFormat)
                throw std::runtime_error("the window's swapchain format changed when it was claimed again");
            SDL_Log("game-ui window claimed again (a new surface)");
        }
        FrameCommands cmd(host.device);
        renderer->beginFrame(cmd.get());
        // 3. The terminal, when its content changed.
        const bool terminalPass = hud && host.terminal && hud->terminal().needsRender();
        if (terminalPass)
            renderer->setTarget(hud->terminal().window().id(),
                                {.texture = host.terminal, .format = kRgba8, .width = host.terminalW,
                                 .height = host.terminalH, .clear = true});
        // 4. The scene. It samples the terminal as last frame left it; a texture created this
        // frame gets its first terminal pass in render(), after this pass, so the quad is left
        // out until the next frame rather than sampling uninitialised texels.
        host.scene->record(cmd.get(), frame, hud && host.terminalW && !terminalFresh ? host.terminal : nullptr);
        // 5, 6. The window's target.
        SDL_GPUTexture* target = host.offscreen;
        Uint32 tw = host.offscreenW, th = host.offscreenH;
        SDL_GPUTextureFormat fmt = kRgba8;
        if (host.claimed) {
            target = nullptr;
            if (!cmd.acquireSwapchain(host.window, &target, &tw, &th)) {
                // Android may destroy the surface under an acquire around a background or a return
                // (VK_ERROR_SURFACE_LOST_KHR): a note, and the next frame claims the window again
                // (above). Any other failure is a GPU error (counted under --exit).
                const std::string_view why = SDL_GetError();
                if (why.find("VK_ERROR_SURFACE_LOST_KHR") != std::string_view::npos) {
                    SDL_Log("game-ui swapchain acquire: surface lost (%s); claiming the window again", SDL_GetError());
                    reclaimWindow = true;
                }
                else if (!std::exchange(loggedAcquireFailure, true))
                    SDL_LogError(SDL_LOG_CATEGORY_GPU, "Acquiring the swapchain failed: %s", SDL_GetError());
            }
            fmt = swapFormat;
        }
        if (target) {
            // The scene image is exactly the window's pixel size; a swapchain a frame behind a
            // resize gets the UI alone (never a stretched scene).
            const bool sceneFits = tw == host.scene->width() && th == host.scene->height();
            if (sceneFits) {
                SDL_GPUBlitInfo blit{};
                blit.source.texture = host.scene->sceneColor();
                blit.source.w = tw;
                blit.source.h = th;
                blit.destination.texture = target;
                blit.destination.w = tw;
                blit.destination.h = th;
                blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
                blit.filter = SDL_GPU_FILTER_NEAREST;
                SDL_BlitGPUTexture(cmd.get(), &blit);
            }
            renderer->setTarget(main.id(), {.texture = target, .format = fmt, .width = tw, .height = th,
                                            .clear = !sceneFits,
                                            .sceneTexture = sceneFits ? host.scene->sceneColor() : nullptr});
        }
        // 7.
        ctx.render();
        cmd.submit();
        if (terminalPass) hud->terminal().markRendered();
        const wb::sdl3::Renderer::Stats now2 = renderer->stats();
        // The counters of the last frame that drew the main window: on the Android emulator SDL's
        // swapchain is out of date after a rotation and many frames get no swapchain texture.
        if (target) {
            lastFrame.layerPasses = now2.layerPasses - statsBefore.layerPasses;
            lastFrame.blurPasses = now2.blurPasses - statsBefore.blurPasses;
            lastFrame.backdropCaptures = now2.backdropCaptures - statsBefore.backdropCaptures;
        }
        statsBefore = now2;
        ++n;
        drawn.frame(target != nullptr);
        if (target && std::exchange(recreated, false)) SDL_Log("game-ui frame-after-recreation");
        if (!target) SDL_WaitEventTimeout(nullptr, 16);  // nothing visible: do not spin
    }

    if (tour && tour->failed()) return 1;
    if (tour && o.exitAfter && !tour->done()) {
        SDL_Log("game-ui-check-failed tour the frame limit came before the tour's end");
        return 1;
    }
    if (o.exitAfter && g_gpuWarnings != 0) {
        SDL_Log("game-ui-check-failed gpu %d SDL_GPU warnings", g_gpuWarnings.load());
        return 1;
    }
    platform.setCloseRequestHandler(nullptr);
    return ui.exitCode();
}

}  // namespace game::host
