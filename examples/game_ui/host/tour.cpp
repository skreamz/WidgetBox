#include "host/tour.hpp"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <SDL3/SDL_log.h>
#include <SDL3/SDL_timer.h>

#include "core/math.hpp"
#include "core/screens/chat_panel.hpp"
#include "core/screens/hud_screen.hpp"
#include "core/screens/inventory_screen.hpp"
#include "core/screens/lobby_screen.hpp"
#include "core/screens/pause_menu.hpp"
#include "core/screens/settings_screen.hpp"
#include "host/options.hpp"
#include "widgetbox/scale_preset.hpp"

namespace game::host {

namespace {

// Frames to let a screen transition (0.3 s slide, 0.25 s fade) and its animations finish.
constexpr int kSettle = 40;
// The most frames a step waits for something before it fails.
constexpr int kPatience = 300;
// Android: frames a rotation's final size must hold before the resized step checks it.
constexpr int kRotationSettle = 30;
// Android: seconds the lifecycle step waits for the device's background and return.
constexpr Uint64 kLifecycleSeconds = 300;
// Android: frames between two "game-ui heartbeat" lines.
constexpr std::uint64_t kHeartbeatFrames = 30;

// One operation of the script: an action (`run` returns why it failed, or ""), a wait of `frames`
// frames, or a wait of at most `frames` frames until `until` holds (else `why` fails the step).
struct Op {
    std::function<std::string()> run;
    std::function<bool()> until;
    int frames = 0;
    std::string why;
};

struct Step {
    const char* name;
    std::vector<Op> ops;
};

wb::Vec2 centreOf(const wb::Widget& w) { return w.mapRectToWindow(w.bounds()).center(); }

// "<w>x<h>", "<x>,<y> <w>x<h>" and "<x>,<y>" for the failure lines.
std::string sizeText(wb::Size s) {
    char b[48];
    std::snprintf(b, sizeof b, "%.0fx%.0f", static_cast<double>(s.w), static_cast<double>(s.h));
    return b;
}
std::string rectText(wb::Rect r) {
    char b[96];
    std::snprintf(b, sizeof b, "%.0f,%.0f %.0fx%.0f", static_cast<double>(r.x), static_cast<double>(r.y),
                  static_cast<double>(r.w), static_cast<double>(r.h));
    return b;
}
std::string pointText(wb::Vec2 p) {
    char b[48];
    std::snprintf(b, sizeof b, "%.0f,%.0f", static_cast<double>(p.x), static_cast<double>(p.y));
    return b;
}

// Turns the camera to look at enemy i's centre of mass (where the shots go).
void aimAt(GameWorld& world, std::size_t i) {
    Camera& cam = world.camera();
    const wb::Vec3 e = world.enemies()[i].pos;
    const float dx = e.x - cam.position.x, dy = e.y + 1.f - cam.position.y, dz = e.z - cam.position.z;
    cam.yaw = std::atan2(dx, -dz);
    cam.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
}

}  // namespace

struct Tour::State {
    TourHost h;
    std::vector<Step> steps;
    std::size_t step = 0, op = 0;
    int waited = 0;
    bool done = false, failed = false;

    // Tour memory between operations.
    int sent = 0;
    std::string sentText;
    wb::ScopedConnection sentConn;
    wb::Size pixelsBefore{}, lastPixels{};
    int stableFrames = 0;                     // the resized step's frames at the window's last size
    wb::Vec2 lobbyClick{};                    // where the lobby step clicked the Ping header
    wb::Size seenPixels{};                    // Android: the window size the tour last logged
    float cameraYaw = 0, cameraFov = 0;  // the camera step's start
    std::size_t hits = 0;                // the fired step's damage numbers
    wb::Vec3 walkFrom{};                 // the controls step's: where the sprint began,
    int roundsBefore = 0;                // and the rounds before the right button fired
    SceneSizes sizesBefore{};
    std::uint64_t scenesBefore = 0;  // the terminal step's: the scenes drawn before its new texture
    std::uint64_t resumesBefore = 0;
    Uint64 lifecycleStart = 0;  // Android: when the lifecycle step began to wait for the device
    // Frames the tour ran, and where the current step began.
    std::uint64_t frames = 0, stepStartFrame = 0;
    Uint64 stepStartTicks = SDL_GetTicks();

    explicit State(TourHost host) : h(std::move(host)) { build(); }

    // ---- Input through the platform's queues ----
    void queue(const wb::Event& e) { h.ctx.queueEvent(h.main.id(), e); }
    void pad(wb::GamepadButton b, bool down) { queue(wb::GamepadEvent{b, down, 0}); }
    // A key of a US keyboard, with its place, as a platform tells it (the controls are bound by place).
    void key(wb::Key k, bool down) { queue(wb::KeyEvent{.key = k, .down = down, .position = k}); }
    void mouse(wb::PointerAction a, wb::Vec2 p, int button = 0) {
        queue(wb::PointerEvent{a, wb::PointerType::Mouse, p, button, 0});
    }

    // Ops: a press is down, a frame, up, then the settle time.
    static Op act(std::function<std::string()> f) { return Op{std::move(f), {}, 0, {}}; }
    static Op act0(std::function<void()> f) {
        return act([fn = std::move(f)] {
            fn();
            return std::string();
        });
    }
    static Op wait(int frames) { return Op{{}, {}, frames, {}}; }
    static Op until(std::function<bool()> cond, std::string why, int frames = kPatience) {
        return Op{{}, std::move(cond), frames, std::move(why)};
    }
    static Op require(std::function<bool()> cond, std::string why) {
        return act([test = std::move(cond), reason = std::move(why)] { return test() ? std::string() : reason; });
    }
    void padPress(std::vector<Op>& ops, wb::GamepadButton b) {
        ops.push_back(act0([this, b] { pad(b, true); }));
        ops.push_back(wait(1));
        ops.push_back(act0([this, b] { pad(b, false); }));
        ops.push_back(wait(kSettle));
    }
    void keyPress(std::vector<Op>& ops, wb::Key k) {
        ops.push_back(act0([this, k] { key(k, true); }));
        ops.push_back(wait(1));
        ops.push_back(act0([this, k] { key(k, false); }));
        ops.push_back(wait(kSettle));
    }
    // A mouse click at a window point given when the op runs.
    void click(std::vector<Op>& ops, std::function<std::optional<wb::Vec2>()> where, std::string missing) {
        auto at = std::make_shared<wb::Vec2>();
        ops.push_back(act([this, find = std::move(where), reason = std::move(missing), at] {
            const std::optional<wb::Vec2> p = find();
            if (!p) return reason;
            *at = *p;
            mouse(wb::PointerAction::Move, *p);
            return std::string();
        }));
        ops.push_back(wait(1));
        ops.push_back(act0([this, at] { mouse(wb::PointerAction::Down, *at); }));
        ops.push_back(wait(1));
        ops.push_back(act0([this, at] { mouse(wb::PointerAction::Up, *at); }));
        ops.push_back(wait(kSettle));
    }
    void log(std::vector<Op>& ops, std::function<std::string()> line) {
        ops.push_back(act([text = std::move(line)] {
            SDL_Log("%s", text().c_str());
            return std::string();
        }));
    }

    // A background and a return, mid game, at the HUD. The desktop sends a background and a foreground in
    // one event pump itself; on Android the step holds the tour here until the device's own HOME
    // and return (the smoke script's). The same screen and focus come back and nothing stays
    // paused.
    void addLifecycle() {
        if (!h.lifecycleBegin) return;
        GameUi& ui = h.ui;
        Step s{"lifecycle", {}};
        if (kDeviceLifecycle) {
            // The wait ends on the device's return, or after kLifecycleSeconds of the tour's own
            // clock (the heartbeats go on meanwhile, so a frame bound alone would let a lost HOME
            // hold the tour for many minutes).
            s.ops.push_back(act0([this] {
                h.lifecycleBegin(false);
                resumesBefore = h.resumes();
                lifecycleStart = SDL_GetTicks();
            }));
            s.ops.push_back(until([this] {
                return h.resumes() > resumesBefore || SDL_GetTicks() - lifecycleStart > kLifecycleSeconds * 1000;
            }, "no background and foreground came from the device", kDevicePatience));
            s.ops.push_back(act([this] {
                if (h.resumes() > resumesBefore) return std::string();
                return "no background and foreground came from the device in " +
                       std::to_string((SDL_GetTicks() - lifecycleStart) / 1000) + " s";
            }));
        } else {
            s.ops.push_back(act0([this] { h.lifecycleBegin(true); }));
        }
        s.ops.push_back(wait(3));
        s.ops.push_back(act([this] { return h.lifecycleCheck(); }));
        s.ops.push_back(require([&ui] { return ui.top() == ScreenId::Hud && ui.gameInputActive(); },
                                "the game did not come back to the hud"));
        log(s.ops, [] { return std::string("game-tour lifecycle ok"); });
        steps.push_back(std::move(s));
    }

    // The scene follows the window's new pixel size (its depth buffer re-created once, never
    // stretched) and the name plates stay on their enemies. The desktop resizes the window; on
    // Android the step logs "game-ui waiting-for-rotation pixels=<w>x<h>" and waits for the
    // rotation's size change instead. That runs in the frame that logs "game-tour lifecycle ok"
    // (operations run until one waits), so a rotation the script starts after the line is the one
    // it measures.
    void addResized() {
        if (!h.windowPixels) return;
        GameUi& ui = h.ui;
        GameWorld& world = h.world;
        Step s{"resized", {}};
        s.ops.push_back(act0([this, &world] {
            const wb::Vec3 t = world.terminalPos();
            world.camera().position = {t.x + 4.f, 6.f, t.z + 12.f};
            aimAt(world, 0);
            pixelsBefore = lastPixels = h.windowPixels();
            stableFrames = 0;
            sizesBefore = h.sceneSizes();
            if (!kDeviceLifecycle) h.main.setWindowSize({static_cast<float>(kResizeW), static_cast<float>(kResizeH)});
            // The smoke script rotates the other way from this (the return from HOME may already
            // have rotated the display to the launcher's portrait).
            if (kDeviceLifecycle)
                SDL_Log("game-ui waiting-for-rotation pixels=%dx%d", static_cast<int>(pixelsBefore.w),
                        static_cast<int>(pixelsBefore.h));
        }));
        // A phone's rotation can pass through an intermediate size (the system bars' insets change
        // in the same transition), so on Android the size must also hold for kRotationSettle frames.
        s.ops.push_back(until([this, &world] {
            aimAt(world, 0);
            const wb::Size px = h.windowPixels();
            if (px.w != lastPixels.w || px.h != lastPixels.h) {
                lastPixels = px;
                stableFrames = 0;
            } else {
                ++stableFrames;
            }
            return (px.w != pixelsBefore.w || px.h != pixelsBefore.h) && px.w == h.sceneImage().w &&
                   px.h == h.sceneImage().h && (!kDeviceLifecycle || stableFrames >= kRotationSettle);
        }, kDeviceLifecycle ? "the scene image did not follow the rotation's new size"
                            : "the scene image did not follow the window's new size",
                              kDeviceLifecycle ? kDevicePatience : 120));
        s.ops.push_back(wait(4));
        s.ops.push_back(act([this, &ui, &world] {
            const wb::Size px = h.windowPixels(), scene = h.sceneImage();
            if (scene.w != px.w || scene.h != px.h)
                return "scene image " + std::to_string(scene.w) + "x" + std::to_string(scene.h) +
                       " != window " + std::to_string(px.w) + "x" + std::to_string(px.h);
            // Once per size the scene was drawn at (the desktop's resize: one).
            const std::uint64_t sizes = h.sceneSizes().sizes - sizesBefore.sizes;
            const std::uint64_t made = h.sceneSizes().recreated - sizesBefore.recreated;
            if (kDeviceLifecycle)
                SDL_Log("game-ui rotated pixels=%dx%d size-changes=%llu scene-recreations=%llu", static_cast<int>(px.w),
                        static_cast<int>(px.h), static_cast<unsigned long long>(sizes),
                        static_cast<unsigned long long>(made));
            if (made != sizes || (kDeviceLifecycle ? sizes < 1 : sizes != 1))
                return "the scene's depth buffer was re-created " + std::to_string(made) + " times for " +
                       std::to_string(sizes) + " scene sizes";
            HudScreen* hud = ui.hud();
            const wb::Widget* plate = hud ? hud->plate(0) : nullptr;
            if (!plate || !hud->anchors().onScreen(*plate)) return std::string("enemy 0's plate is not on screen");
            const wb::Size view = h.main.layoutSize();
            const Enemy& e = world.enemies()[0];
            const auto pr = projectPoint(world.camera().viewProj(view),
                                         {e.pos.x, e.pos.y + HudScreen::kPlateHeight, e.pos.z}, view);
            if (!pr) return std::string("enemy 0 does not project");
            const wb::Rect r = plate->windowTransform().mapBounds(plate->bounds());
            const float dx = r.x + r.w * 0.5f - pr->viewport.x * view.w;
            const float dy = r.y + r.h - pr->viewport.y * view.h;
            if (std::fabs(dx) > 1.f || std::fabs(dy) > 1.f)
                return "enemy 0's plate is " + std::to_string(dx) + ", " + std::to_string(dy) + " off its anchor";
            return std::string();
        }));
        log(s.ops, [] { return std::string("game-tour resized ok"); });
        steps.push_back(std::move(s));
    }

    // The scene shows the terminal of its own frame, not of the one before. A new density gives the
    // terminal a new texture, which holds nothing until it is drawn: the first scene after the change
    // gets it only when the terminal is drawn before the scene.
    //   Vulkan tells the texture's size: it must be the new one, so an old texture fails.
    //   SDL_GPU does not: there the check proves that the scene got a texture at all, and it is the
    //   new one only by worldTexture's contract (null until the screen is drawn at its size).
    // A frame that misses the window draws no scene, so it delays the check. On Vulkan it does draw
    // the terminal, so the next scene finds it ready: after a miss the order is not proved.
    void addSameFrame(std::vector<Op>& ops) {
        const auto density = [this](float scale) {
            return act([this, scale] {
                HudScreen* hud = h.ui.hud();
                if (!hud) return std::string("the hud is gone");
                if (!h.terminalSample().sampled) return std::string("the scene does not show the terminal");
                wb::Window& w = hud->terminal().window();
                w.setDpiScale(w.dpiScale() * scale);
                scenesBefore = h.terminalSample().scenes;
                return std::string();
            });
        };
        const auto drawn = [this] {
            return until([this] { return h.terminalSample().scenes > scenesBefore; },
                         "no scene was drawn after the terminal's texture changed");
        };
        const auto fresh = [this] {
            return act([this] {
                HudScreen* hud = h.ui.hud();
                if (!hud) return std::string("the hud is gone");
                const TerminalSample shown = h.terminalSample();
                if (!shown.sampled) return std::string("the scene did not show the terminal drawn in the same frame");
                const wb::Size want = hud->terminal().pixelSize();
                if (shown.pixels && (shown.pixels->w != want.w || shown.pixels->h != want.h))
                    return "the scene showed a terminal of " + sizeText(*shown.pixels) + ", not " + sizeText(want);
                return std::string();
            });
        };
        for (const float scale : {0.5f, 2.f}) {  // and back
            ops.push_back(density(scale));
            ops.push_back(drawn());
            ops.push_back(fresh());
        }
    }

    // ---- The script ----
    void build() {
        GameUi& ui = h.ui;
        GameWorld& world = h.world;
        wb::Context& ctx = h.ctx;

        {
            Step s{"menu", {}};
            s.ops.push_back(act0([this, &ctx] {
                SDL_Log("game-ui-ready renderer=%s", h.renderer);
                ctx.queueGamepadDevice(
                    {.gamepadId = 0, .connected = true, .type = wb::GamepadType::Xbox, .name = "Tour pad"});
                ctx.setInputFamily(wb::InputFamily::Xbox);
            }));
            if (kDeviceLifecycle && h.windowPixels) {
                // Android: a game is played in landscape (in portrait the lobby's Ping column is
                // off screen). The launcher in front may have kept the display in portrait, so the
                // tour holds here until the window is wider than tall and has kept that size for
                // kRotationSettle frames (a rotation can pass through intermediate sizes, and a
                // late one can follow). It logs "game-ui waiting-for-landscape pixels=<w>x<h>" at
                // the start and again at every size change while it waits, so the newest line is
                // the window's size now; the smoke script rotates while that shows a portrait size.
                // Then "game-ui landscape-held pixels=<w>x<h>".
                s.ops.push_back(act0([this] {
                    lastPixels = h.windowPixels();
                    stableFrames = 0;
                    SDL_Log("game-ui waiting-for-landscape pixels=%dx%d", static_cast<int>(lastPixels.w),
                            static_cast<int>(lastPixels.h));
                }));
                s.ops.push_back(until([this] {
                    const wb::Size px = h.windowPixels();
                    if (px.w != lastPixels.w || px.h != lastPixels.h) {
                        lastPixels = px;
                        stableFrames = 0;
                        SDL_Log("game-ui waiting-for-landscape pixels=%dx%d", static_cast<int>(px.w),
                                static_cast<int>(px.h));
                    }
                    const bool landscape = px.w > px.h && px.w == h.sceneImage().w && px.h == h.sceneImage().h;
                    stableFrames = landscape ? stableFrames + 1 : 0;
                    return stableFrames >= kRotationSettle;
                }, "the window did not turn to landscape and hold it", kDevicePatience));
                s.ops.push_back(act0([this] {
                    SDL_Log("game-ui landscape-held pixels=%dx%d frames=%d", static_cast<int>(lastPixels.w),
                            static_cast<int>(lastPixels.h), stableFrames);
                }));
            }
            s.ops.push_back(wait(kSettle));
            s.ops.push_back(require([&ui] { return ui.top() == ScreenId::MainMenu && ui.mainMenu(); },
                                    "the main menu is not the top screen"));
            log(s.ops, [] { return std::string("game-tour menu"); });
            steps.push_back(std::move(s));
        }
        {
            Step s{"lobby", {}};
            s.ops.push_back(act0([&ui] { ui.openLobby(); }));
            s.ops.push_back(until([&ui] { return ui.top() == ScreenId::Lobby && ui.lobby(); }, "the lobby did not open"));
            s.ops.push_back(wait(kSettle));
            // A click on the ping column's header sorts by ping. The point comes from the layout
            // at click time (the header's own frame mapped to the window's).
            click(s.ops, [this, &ui]() -> std::optional<wb::Vec2> {
                if (!ui.lobby()) return std::nullopt;
                const wb::TableView& t = ui.lobby()->table();
                const wb::TableHeader& header = t.header();
                const wb::Rect r = header.sectionRect(t.columnIndex("ping").value());
                if (!(r.w > 0)) return std::nullopt;
                lobbyClick = header.mapRectToWindow(r).center();
                return lobbyClick;
            }, "the ping header has no section");
            s.ops.push_back(act([this, &ui] {
                LobbyScreen* l = ui.lobby();
                if (!l) return std::string("the lobby is gone");
                const wb::TableView& t = l->table();
                const std::size_t ping = t.columnIndex("ping").value();
                bool sorted = t.sortColumn() == ping && l->shownCount() > 1;
                for (std::size_t i = 1; sorted && i < l->shownCount(); ++i)
                    if (l->shownRow(i - 1).ping > l->shownRow(i).ping) sorted = false;
                if (sorted) return std::string();
                // Why: the window and the geometry the click was aimed with, as laid out now.
                const wb::TableHeader& header = t.header();
                const std::optional<std::size_t> col = t.sortColumn();
                std::string why = "the header click did not sort the rows by ping:";
                if (h.windowPixels) why += " window pixels=" + sizeText(h.windowPixels());
                why += " layout=" + sizeText(h.main.layoutSize());
                why += " table=" + rectText(t.mapRectToWindow(t.bounds()));
                why += " header=" + rectText(header.mapRectToWindow(header.bounds()));
                why += " ping=" + rectText(header.mapRectToWindow(header.sectionRect(ping)));
                why += " click=" + pointText(lobbyClick);
                why += " sort=" + (col ? t.column(*col).title : std::string("none"));
                why += " rows=" + std::to_string(l->shownCount());
                return why;
            }));
            log(s.ops, [] { return std::string("game-tour lobby sorted=ping"); });
            steps.push_back(std::move(s));
        }
        {
            Step s{"joined", {}};
            click(s.ops, [&ui]() -> std::optional<wb::Vec2> {
                if (!ui.lobby()) return std::nullopt;
                return centreOf(ui.lobby()->join());
            }, "the lobby is gone");
            s.ops.push_back(until([&ui] { return ui.top() == ScreenId::Hud && ui.hud(); },
                                  "Join did not load into the hud"));
            s.ops.push_back(wait(kSettle));
            log(s.ops, [] { return std::string("game-tour joined"); });
            steps.push_back(std::move(s));
        }
        {
            Step s{"hud", {}};
            s.ops.push_back(require([&ui] { return ui.hud() && ui.hud()->anchorCount() == 7; },
                                    "the hud does not hold 7 anchors"));
            s.ops.push_back(require([&ui] { return ui.gameInputActive() && ui.terminalWindow(); },
                                    "the hud does not own the input, or has no terminal"));
            log(s.ops, [&ui] {
                return "game-tour hud anchors=" + std::to_string(ui.hud()->anchorCount()) +
                       " live=" + std::to_string(ui.hud()->liveTransients());
            });
            steps.push_back(std::move(s));
        }
        if (kDeviceLifecycle) {
            addLifecycle();
            addResized();
        }
        {
            // A one-finger drag of 100 units turns the camera by 0.5 rad (100 x 0.005); a spread
            // from span 100 to 150 narrows the field of view 1.5 times. Bounded by frames, not
            // time: one move per frame, so a slow device runs the same script.
            Step s{"camera", {}};
            auto where = [this] {
                const wb::Size v = h.main.layoutSize();
                return wb::Vec2{v.w * 0.6f, v.h * 0.3f};
            };
            auto touch = [this](wb::PointerAction a, wb::Vec2 p, std::uint64_t id) {
                queue(wb::PointerEvent{a, wb::PointerType::Touch, p, 0, id});
            };
            constexpr int kMoves = 10;
            s.ops.push_back(act0([this, where, touch, &world] {
                cameraYaw = world.camera().yaw;
                cameraFov = world.camera().fovY;
                touch(wb::PointerAction::Down, where(), 101);
            }));
            s.ops.push_back(wait(1));
            for (int i = 1; i <= kMoves; ++i) {
                s.ops.push_back(act0([where, touch, i] {
                    const wb::Vec2 c = where();
                    touch(wb::PointerAction::Move, {c.x + 10.f * static_cast<float>(i), c.y}, 101);
                }));
                s.ops.push_back(wait(1));
            }
            s.ops.push_back(act0([where, touch] {
                const wb::Vec2 c = where();
                touch(wb::PointerAction::Up, {c.x + 100.f, c.y}, 101);
            }));
            s.ops.push_back(wait(3));
            s.ops.push_back(require([this, &world] {
                return std::fabs(world.camera().yaw - cameraYaw - 0.5f) <= 0.01f;
            }, "a 100 unit drag did not turn the camera by 0.5 rad"));
            s.ops.push_back(act0([where, touch] {
                const wb::Vec2 c = where();
                touch(wb::PointerAction::Down, {c.x - 50, c.y}, 102);
                touch(wb::PointerAction::Down, {c.x + 50, c.y}, 103);
            }));
            s.ops.push_back(wait(1));
            for (int i = 1; i <= kMoves; ++i) {
                s.ops.push_back(act0([where, touch, i] {
                    const wb::Vec2 c = where();
                    const float half = 50.f + 2.5f * static_cast<float>(i);
                    touch(wb::PointerAction::Move, {c.x - half, c.y}, 102);
                    touch(wb::PointerAction::Move, {c.x + half, c.y}, 103);
                }));
                s.ops.push_back(wait(1));
            }
            s.ops.push_back(act0([where, touch] {
                const wb::Vec2 c = where();
                touch(wb::PointerAction::Up, {c.x - 75, c.y}, 102);
                touch(wb::PointerAction::Up, {c.x + 75, c.y}, 103);
            }));
            s.ops.push_back(wait(3));
            s.ops.push_back(require([this, &world] {
                return std::fabs(cameraFov / world.camera().fovY - 1.5f) <= 0.01f;
            }, "a spread from 100 to 150 did not narrow the field of view 1.5 times"));
            log(s.ops, [&world] {
                char b[64];
                std::snprintf(b, sizeof b, "game-tour camera yaw=%.2f fov=%.2f", static_cast<double>(world.camera().yaw),
                              static_cast<double>(world.camera().fovY));
                return std::string(b);
            });
            steps.push_back(std::move(s));
        }
        {
            // The left mouse button held on the HUD, aimed at enemy 0, until it is hit.
            Step s{"fired", {}};
            auto centre = [this] {
                const wb::Size v = h.main.layoutSize();
                return wb::Vec2{v.w * 0.5f, v.h * 0.6f};
            };
            s.ops.push_back(act0([this, centre] {
                mouse(wb::PointerAction::Move, centre());
                aimAt(h.world, 0);
            }));
            s.ops.push_back(wait(1));
            s.ops.push_back(act0([this, centre] { mouse(wb::PointerAction::Down, centre()); }));
            s.ops.push_back(until([&world] {
                aimAt(world, 0);
                return world.enemies()[0].health < 100;
            }, "holding fire on enemy 0 did not hit it", 240));
            // Counted in the hit's own frame: the numbers fade in real time, which on a slow device is
            // only a frame or two.
            s.ops.push_back(act([this, &ui] {
                hits = ui.hud() ? ui.hud()->liveTransients() : 0;
                return hits > 0 ? std::string() : std::string("the hit spawned no damage number");
            }));
            s.ops.push_back(act0([this, centre] { mouse(wb::PointerAction::Up, centre()); }));
            s.ops.push_back(wait(2));
            log(s.ops, [this] { return "game-tour fired hits=" + std::to_string(hits); });
            steps.push_back(std::move(s));
        }
        {
            // Y opens the chat (its field takes the focus), the text goes to the field, Enter sends.
            Step s{"chat", {}};
            padPress(s.ops, wb::GamepadButton::Y);
            s.ops.push_back(require([&ui] { return ui.chat() && ui.chat()->isOpen() && !ui.gameInputActive(); },
                                    "Y did not open the chat"));
            s.ops.push_back(act0([this, &ui] {
                sentConn = ui.chat()->sent.connect([this](std::string_view t) {
                    ++sent;
                    sentText = std::string(t);
                });
                queue(wb::TextInputEvent{"gg wp"});
            }));
            s.ops.push_back(wait(2));
            keyPress(s.ops, wb::Key::Enter);
            s.ops.push_back(require([this, &ui] {
                return sent == 1 && sentText == "gg wp" && ui.chat() && !ui.chat()->isOpen() && ui.gameInputActive();
            }, "Enter did not send the line and close the chat"));
            s.ops.push_back(act0([this] { sentConn.disconnect(); }));
            log(s.ops, [] { return std::string("game-tour chat sent"); });
            steps.push_back(std::move(s));
        }
        {
            Step s{"pause", {}};
            keyPress(s.ops, wb::Key::Escape);
            s.ops.push_back(require([&ui] {
                return ui.top() == ScreenId::Pause && ui.pause() && ui.pause()->style().effects.backdrop.has_value();
            }, "Escape did not open the blurred pause menu"));
            log(s.ops, [] { return std::string("game-tour pause blur"); });
            steps.push_back(std::move(s));
        }
        {
            // From the pause menu: the pad picks the sword up and drops it on the weapon slot.
            Step s{"inventory", {}};
            s.ops.push_back(act0([this] {
                if (h.ui.pause()) h.ui.pause()->inventory().focus();
            }));
            s.ops.push_back(wait(1));
            padPress(s.ops, wb::GamepadButton::A);
            s.ops.push_back(require([&ui] { return ui.top() == ScreenId::Inventory && ui.inventory(); },
                                    "A on Inventory did not open the inventory"));
            s.ops.push_back(require([&ui] { return ui.inventory()->itemAt(0) == 0; }, "the sword is not in slot 0"));
            s.ops.push_back(act0([&ui] { ui.inventory()->activateSlot(0); }));
            s.ops.push_back(wait(2));
            s.ops.push_back(act0([&ui] { ui.inventory()->activateSlot(Inventory::kBagSlots); }));
            s.ops.push_back(wait(kSettle));
            s.ops.push_back(require([&ui] {
                InventoryScreen* inv = ui.inventory();
                return inv && inv->itemAt(Inventory::kBagSlots) == 0 && inv->itemAt(0) == Inventory::kEmpty;
            }, "the sword did not move to the weapon slot"));
            padPress(s.ops, wb::GamepadButton::B);
            s.ops.push_back(require([&ui] { return ui.top() == ScreenId::Pause; }, "B did not return to the pause menu"));
            log(s.ops, [] { return std::string("game-tour inventory moved"); });
            steps.push_back(std::move(s));
        }
        {
            // Settings from the pause menu: the phone preset applies live; then back to the desktop
            // preset and B, B: back to the pause menu, then the HUD.
            Step s{"settings", {}};
            s.ops.push_back(act0([&ui] { ui.openSettings(); }));
            s.ops.push_back(until([&ui] { return ui.top() == ScreenId::Settings && ui.settingsScreen(); },
                                  "the settings did not open"));
            s.ops.push_back(wait(kSettle));
            s.ops.push_back(act0([&ui] {
                ui.settingsScreen()->preset().setSelected(3);
                ui.settingsScreen()->preset().changed.emit(std::size_t{3});
            }));
            s.ops.push_back(wait(kSettle));
            s.ops.push_back(require([&ctx] { return ctx.scalePreset().name == wb::presets::phone().name; },
                                    "the phone preset did not apply"));
            log(s.ops, [] { return std::string("game-tour settings preset=phone"); });
            s.ops.push_back(act0([&ui] {
                ui.settingsScreen()->preset().setSelected(0);
                ui.settingsScreen()->preset().changed.emit(std::size_t{0});
            }));
            s.ops.push_back(wait(kSettle));
            padPress(s.ops, wb::GamepadButton::B);
            s.ops.push_back(require([&ui] { return ui.top() == ScreenId::Pause; }, "B did not leave the settings"));
            padPress(s.ops, wb::GamepadButton::B);
            s.ops.push_back(require([&ui, &ctx] {
                return ui.top() == ScreenId::Hud && ctx.scalePreset().name == wb::presets::desktop().name;
            }, "B on the pause menu did not resume the game"));
            steps.push_back(std::move(s));
        }
        {
            // The Controls page: sprint moves to the left Shift key and fire to the right mouse
            // button, which Look around had. Then both work in the hud.
            Step s{"controls", {}};
            keyPress(s.ops, wb::Key::Escape);
            s.ops.push_back(require([&ui] { return ui.top() == ScreenId::Pause; }, "Escape did not pause"));
            s.ops.push_back(act0([&ui] { ui.openSettings(); }));
            s.ops.push_back(until([&ui] { return ui.top() == ScreenId::Settings && ui.settingsScreen(); },
                                  "the settings did not open"));
            s.ops.push_back(wait(kSettle));
            s.ops.push_back(act0([&ui] { ui.settingsScreen()->tabs().setCurrent(2); }));
            s.ops.push_back(wait(kSettle));
            const auto capture = [this, &ui, &s](Action a) {
                s.ops.push_back(act0([&ui, a] { ui.settingsScreen()->keyButton(a).focus(); }));
                s.ops.push_back(wait(kSettle));  // its row scrolls into view
                s.ops.push_back(act0([this] { pad(wb::GamepadButton::A, true); }));
                s.ops.push_back(wait(1));
                s.ops.push_back(act0([this] { pad(wb::GamepadButton::A, false); }));
                s.ops.push_back(wait(2));
                s.ops.push_back(require([&ui, a] { return ui.settingsScreen()->keyButton(a).capturing(); },
                                        std::string("A did not start the capture of ") + actionName(a)));
            };
            capture(Action::Sprint);
            keyPress(s.ops, wb::Key::LeftShift);
            capture(Action::Fire);
            const auto rightButton = [this, &ui](wb::PointerAction a) {
                return act0([this, &ui, a] { mouse(a, centreOf(ui.settingsScreen()->keyButton(Action::Fire)), 2); });
            };
            s.ops.push_back(rightButton(wb::PointerAction::Down));
            s.ops.push_back(wait(1));
            s.ops.push_back(rightButton(wb::PointerAction::Up));
            s.ops.push_back(wait(2));
            s.ops.push_back(require([&ui] {
                const Controls& c = ui.controls();
                return c.binding(Action::Sprint) == wb::InputBinding{.input = wb::Key::LeftShift, .physical = true} &&
                       c.binding(Action::Fire) == wb::InputBinding{.input = wb::MouseButton::Secondary};
            }, "sprint is not on the left Shift key, or fire not on the right mouse button"));
            s.ops.push_back(require([&ui] {
                return !ui.controls().binding(Action::Look) &&
                       ui.settingsScreen()->controlsNote().text().find("Look around has no key now") != std::string::npos;
            }, "the screen does not say that Look around lost the right mouse button"));
            padPress(s.ops, wb::GamepadButton::B);
            padPress(s.ops, wb::GamepadButton::B);
            s.ops.push_back(require([&ui] { return ui.top() == ScreenId::Hud && ui.gameInputActive(); },
                                    "B, B did not resume the game"));
            s.ops.push_back(act0([this, &world] {
                walkFrom = world.camera().position;
                key(wb::Key::LeftShift, true);
                key(wb::Key::W, true);
            }));
            s.ops.push_back(until([this, &ui, &world] {
                const wb::Vec3 p = world.camera().position;
                return ui.input().sprint && std::hypot(p.x - walkFrom.x, p.z - walkFrom.z) > 0.5f;
            }, "the left Shift key and W did not sprint"));
            s.ops.push_back(act0([this] {
                key(wb::Key::W, false);
                key(wb::Key::LeftShift, false);
            }));
            s.ops.push_back(wait(2));
            s.ops.push_back(require([&ui] { return !ui.input().sprint; }, "the sprint did not end with its key"));
            const auto hudButton = [this](wb::PointerAction a) {
                return act0([this, a] {
                    const wb::Size v = h.main.layoutSize();
                    mouse(a, {v.w * 0.5f, v.h * 0.6f}, 2);
                });
            };
            s.ops.push_back(act0([this, &world] { roundsBefore = world.ammo(); }));
            s.ops.push_back(hudButton(wb::PointerAction::Down));
            s.ops.push_back(until([this, &world] { return world.ammo() < roundsBefore; },
                                  "the right mouse button did not fire"));
            s.ops.push_back(hudButton(wb::PointerAction::Up));
            s.ops.push_back(wait(2));
            log(s.ops, [&ui] {
                const Controls& c = ui.controls();
                return "game-tour controls sprint=" + c.binding(Action::Sprint)->save() +
                       " fire=" + c.binding(Action::Fire)->save();
            });
            steps.push_back(std::move(s));
        }
        {
            // A click on the terminal's button through the program's ray input.
            Step s{"terminal", {}};
            s.ops.push_back(act0([&world] {
                const wb::Vec3 t = world.terminalPos();
                world.camera().position = {t.x, 2.f, t.z + 2.f};
                world.camera().yaw = 0;
                world.camera().pitch = 0;
            }));
            s.ops.push_back(wait(2));
            auto at = std::make_shared<std::optional<wb::Vec2>>();
            s.ops.push_back(act([this, at] {
                HudScreen* hud = h.ui.hud();
                if (!hud) return std::string("the hud is gone");
                const wb::Rect r = hud->terminalButton().bounds();
                const float u = (r.x + r.w / 2) / HudScreen::kTerminalUnits.w;
                const float v = (r.y + r.h / 2) / HudScreen::kTerminalUnits.h;
                const wb::Vec3 c = h.world.terminalPos();
                const wb::Vec3 p{c.x + (u - 0.5f) * GameWorld::kTerminalSize.w,
                                 c.y + (0.5f - v) * GameWorld::kTerminalSize.h, c.z};
                const wb::Size view = h.main.layoutSize();
                const auto pr = projectPoint(h.world.camera().viewProj(view), p, view);
                if (!pr || pr->behind) return std::string("the terminal's button is not in view");
                *at = wb::Vec2{pr->viewport.x * view.w, pr->viewport.y * view.h};
                h.rayPointer(**at, false, false);
                return std::string();
            }));
            s.ops.push_back(wait(1));
            s.ops.push_back(act0([this, at] { h.rayPointer(**at, true, false); }));
            s.ops.push_back(wait(1));
            s.ops.push_back(act0([this, at] { h.rayPointer(**at, false, true); }));
            s.ops.push_back(wait(6));
            s.ops.push_back(require([&ui] {
                return ui.hud() && ui.hud()->terminalClicks() == 1 && ui.hud()->terminal().hasFocus();
            }, "the ray click did not press the terminal's button"));
            keyPress(s.ops, wb::Key::Escape);
            s.ops.push_back(require([&ui] {
                return ui.top() == ScreenId::Hud && ui.hud() && !ui.hud()->terminal().hasFocus() && ui.gameInputActive();
            }, "Escape did not leave the terminal"));
            if (h.terminalSample) addSameFrame(s.ops);
            log(s.ops, [] { return std::string("game-tour terminal clicked"); });
            steps.push_back(std::move(s));
        }
        // The desktop: after the terminal. Android: right after the hud step (see addLifecycle).
        if (!kDeviceLifecycle) {
            addLifecycle();
            addResized();
        }
        {
            Step s{"quit-to-menu", {}};
            keyPress(s.ops, wb::Key::Escape);
            s.ops.push_back(require([&ui] { return ui.top() == ScreenId::Pause && ui.pause(); },
                                    "Escape did not pause"));
            s.ops.push_back(act0([this] {
                if (h.ui.pause()) h.ui.pause()->quitToMenu().focus();
            }));
            s.ops.push_back(wait(1));
            padPress(s.ops, wb::GamepadButton::A);
            s.ops.push_back(until([&ui] { return ui.top() == ScreenId::MainMenu && ui.stack().depth() == 1; },
                                  "Quit to menu did not return to the main menu"));
            s.ops.push_back(wait(kSettle));
            s.ops.push_back(require([&ui] { return !ui.hud() && !ui.terminalWindow() && !ui.pause(); },
                                    "screens of the session are still alive"));
            log(s.ops, [] { return std::string("game-tour quit-to-menu"); });
            steps.push_back(std::move(s));
        }
    }

    void fail(const std::string& why) {
        SDL_Log("game-ui-check-failed %s %s", steps[step].name, why.c_str());
        failed = done = true;
    }

    void frame() {
        if (done) return;
        ++frames;
        // Android: a sign of life for the smoke script, whose marker waits reset on every new line.
        if (kDeviceLifecycle && frames % kHeartbeatFrames == 0 && step < steps.size())
            SDL_Log("game-ui heartbeat frame=%llu step=%s", static_cast<unsigned long long>(frames), steps[step].name);
        // Android: every window size, with the step it came in, so a failure's log shows them.
        if (kDeviceLifecycle && h.windowPixels && step < steps.size()) {
            const wb::Size px = h.windowPixels();
            if (px.w != seenPixels.w || px.h != seenPixels.h) {
                seenPixels = px;
                SDL_Log("game-ui window-size pixels=%dx%d step=%s frame=%llu", static_cast<int>(px.w),
                        static_cast<int>(px.h), steps[step].name, static_cast<unsigned long long>(frames));
            }
        }
        // Runs actions until one waits (a wait or an until that does not hold yet).
        while (!done) {
            if (step == steps.size()) {
                done = true;
                return;
            }
            Step& st = steps[step];
            if (op == st.ops.size()) {
                // Where the time goes (logged only: the tour's bounds are frames).
                const Uint64 now = SDL_GetTicks();
                SDL_Log("game-ui step-time step=%s frames=%llu seconds=%.1f", st.name,
                        static_cast<unsigned long long>(frames - stepStartFrame),
                        static_cast<double>(now - stepStartTicks) / 1000.0);
                stepStartFrame = frames;
                stepStartTicks = now;
                if (h.onStep) {
                    if (std::string why = h.onStep(st.name); !why.empty()) return fail(why);
                }
                ++step;
                op = 0;
                continue;
            }
            Op& o = st.ops[op];
            if (o.run) {
                if (std::string why = o.run(); !why.empty()) return fail(why);
                ++op;
                continue;
            }
            if (o.until) {
                if (o.until()) {
                    waited = 0;
                    ++op;
                    continue;
                }
                if (++waited > o.frames) return fail(o.why);
                return;
            }
            if (waited++ < o.frames) return;
            waited = 0;
            ++op;
        }
    }
};

std::string DrawnFrames::endStep(const char* step, std::uint64_t creations, const char* what,
                                 std::optional<std::uint64_t> remade) {
    const std::uint64_t d = drawn_ - drawnBefore_, u = undrawn_ - undrawnBefore_, c = creations - creationsBefore_;
    drawnBefore_ = drawn_;
    undrawnBefore_ = undrawn_;
    creationsBefore_ = creations;
    const std::uint64_t again = remade ? *remade - remadeBefore_ : 0;
    remadeBefore_ = remade.value_or(0);
    SDL_Log("game-ui frames step=%s drawn=%llu undrawn=%llu %s=%llu%s", step, static_cast<unsigned long long>(d),
            static_cast<unsigned long long>(u), what, static_cast<unsigned long long>(c),
            remade ? (" remade=" + std::to_string(again)).c_str() : "");
    const bool checked = settled_;
    if (std::string_view(step) == "resized") settled_ = true;
    if (!checked) return "";
    if (d * 2 < d + u)
        return "only " + std::to_string(d) + " of " + std::to_string(d + u) + " frames reached the window";
    if (again != 0)
        return "the swapchain was made again " + std::to_string(again) +
               " times with the same size and transform after the resize settled";
    return "";
}

Tour::Tour(TourHost host) : s_(std::make_unique<State>(std::move(host))) {}
Tour::~Tour() = default;
void Tour::frame() { s_->frame(); }
bool Tour::done() const { return s_->done; }
bool Tour::failed() const { return s_->failed; }

}  // namespace game::host
