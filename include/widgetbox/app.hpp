// Standalone run mode: wb::App opens an SDL3 window and runs the loop. Includes no SDL header.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "widgetbox/context.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/scale_preset.hpp"
#include "widgetbox/theme_file.hpp"

/// SDL's event, declared as <SDL3/SDL_events.h> does (App::setEventFilter).
union SDL_Event;

namespace wb {

/// @addtogroup app
/// @{

class FileSystem;
class ProcessLauncher;

namespace sdl3 {
class Platform;
class Renderer;
}  // namespace sdl3

namespace detail {
struct AppAccess;   // test access (src/sdl3/app_detail.hpp)
class AppRenderer;  // what the App asks of a renderer (src/sdl3/app_renderer.hpp)
}  // namespace detail

/// `headless` means no GPU renderer: the window and the loop run, frames are painted but not
/// presented. No window appears either: on the desktop such an App starts SDL on a video driver
/// without a display (see "SDL" at App). `installText` installs wb::text (when it is built) as the
/// font provider.
struct AppOptions {
    std::string title = "WidgetBox";
    Size size{960, 640};
    bool installText = true;
    bool headless = false;
    bool gpuDebug = false;
    /// Design-resolution scaling: when set, the App keeps Context::setUserScale(fitScale(main
    /// window size(), *designSize, designFit)) up to date, once at start and on each change of
    /// the main window's size (Window::resized); a zero-sized (minimized) window keeps the last
    /// scale. It owns the host user scale while set: a setUserScale of the app's own is replaced
    /// at the next resize. A scale preset (Context::setScalePreset) still multiplies in. Only the
    /// main window is fitted; a multi-window app calls fitScale itself.
    std::optional<Size> designSize{};
    /// How designSize fits the main window (see ScaleFit).
    ScaleFit designFit = ScaleFit::Contain;
    /// The main window's size limits (Window::setMinSize, setMaxSize; a zero side is no limit) and
    /// whether the user can resize it (Window::setResizable). `size` is kept within them. Ignored
    /// on phones.
    ///@{
    Size minSize{};
    Size maxSize{};
    bool resizable = true;
    ///@}
    /// The state the main window opens in, asked for before it is shown (phones: Fullscreen only).
    WindowState windowState = WindowState::Normal;
    /// Whether frames wait for the display's refresh (App::setVsync).
    bool vsync = true;
    /// The most frames per second, 0 for no limit (App::setFrameLimit).
    double frameLimit = 0;
    /// Whether the display stays on while the app runs (App::setKeepAwake).
    bool keepAwake = false;
    /// Whether file dialogs (openFileDialog with fileSystem()) are the system's own on Windows,
    /// macOS and Linux (sdl3::FileSystem::setNativeDialogs). Ignored when headless, and on phones.
    bool nativeFileDialogs = false;
    /// Makes the renderer that draws the App's windows. Empty (the default): SDL's, which
    /// App::renderer() returns and gpuDebug applies to. For Vulkan: wb::vulkan::appRenderer()
    /// (app_vulkan.hpp, widgetbox::app_vulkan). Not called when headless. The type is internal: only
    /// a WidgetBox library makes one.
    std::function<std::unique_ptr<detail::AppRenderer>()> renderer{};
};

/// An app lifecycle event: SDL's six lifecycle events, plus DeviceReset, reported after the App
/// re-created a lost GPU device. See App::setLifecycleHandler.
enum class Lifecycle {
    WillEnterBackground,
    DidEnterBackground,
    WillEnterForeground,
    DidEnterForeground,
    LowMemory,
    Terminating,
    DeviceReset,
};

/// The timeout for one blocking wait of the loop, in ms: 0 if a redraw is pending and a window is
/// visible, otherwise ceil(max(0, nextTimerSeconds) * 1000) clamped to INT_MAX when a timer is
/// pending, otherwise -1 (wait forever). A NaN timer counts as 0.
int waitTimeoutMs(bool needsRedraw, bool anyWindowVisible, std::optional<double> nextTimerSeconds);

/// A Context with an SDL3 platform, a main window and (unless headless) an owning GPU renderer.
///
/// Loop step, iterate(mayBlock):
///   1. Platform::syncWindows.
///   2. A continuous App (setContinuous) requests a redraw. If mayBlock and no quit was requested,
///      wait for an event, up to waitTimeoutMs(needsRedraw, any window visible,
///      timeUntilNextTimer). A window not yet shown counts as visible; a minimized, occluded or
///      hidden one does not. The wait never consumes the event. With a frame limit (setFrameLimit)
///      a pending redraw waits until the next frame is due, and an event, a post or a sooner timer
///      still ends the wait at once. So does a redraw after a frame that no window showed (none had
///      a swapchain image, or the frame failed), for up to 16 ms from that frame: vsync does not
///      hold such frames back. That never delays a window's first frame after it is shown, and a
///      headless App never waits for it. After an exception from the update handler, or one that
///      left events not yet given to Context::update, and after a lifecycle handler that started
///      something, the next iterate does not wait; when its step throws too, the one after waits up
///      to 16 ms. Nor does the first iterate(true) called inside the update handler wait: the
///      update of the step around it is still due.
///   3. Drain every pending SDL event: the event filter (setEventFilter) first, then
///      Platform::processEvent, or Platform::noteKeptInput when the filter kept it.
///      SDL_EVENT_QUIT closes the main window (see below) on the desktop and calls quit(0) on
///      phones.
///   4. The update handler (setUpdateHandler), unless suspended. Then Context::update with the real
///      elapsed time, and Platform::syncWindows again, so a window created during update has the
///      display's scale before its first frame (if that changed anything, one more frame is
///      requested to lay it out).
///   5. Context::render if a redraw is needed and, with a frame limit, the next frame is due
///      (otherwise the request stays for a later iterate). The main window and detached windows
///      (Platform::setCreateHidden) are created hidden and shown after their first rendered frame.
///      With a renderer that frame was not presented (a hidden window has no swapchain image),
///      so showing requests one more frame.
///   6. The device-loss step (see "GPU device loss" below).
/// Returns false once quit() has been called.
///
/// Live resize: on Windows and macOS the OS runs a modal loop while the user drags a window edge,
/// so iterate() is stalled inside SDL's event pump. An SDL event watch then draws from inside that
/// loop: for each SDL_EVENT_WINDOW_EXPOSED with data1 == 1 it runs Platform::syncWindows, requests
/// a redraw and runs steps 4-5 (the update handler, update with the real elapsed time, render,
/// show). It acts only on the thread that constructed the App, only while the App is idle (outside
/// iterate, or inside its SDL wait or poll, never during processEvent, update, render or the show
/// step) and never re-entrantly; any other expose, thread or moment is left to the loop. Such an
/// event pushed by the host on the UI thread outside iterate is drawn the same way. An exception
/// from a watch frame never unwinds through SDL: the next iterate() rethrows it (the first one,
/// after draining the pending events, before its own update), or ~App logs it with SDL_LogError if
/// no iterate() follows. Elsewhere (Linux) nothing changes: there is no modal loop and data1 is
/// never 1.
///
/// Closing a window calls Window::requestClose(): its close handler decides what closing means
/// (and an exception from it propagates out of iterate()). The main window without a handler
/// calls quit(0); with one, the App quits only when the handler calls quit() (an editor asks
/// about unsaved changes first, say). SDL_EVENT_QUIT (macOS's Quit menu item, SIGINT, and the
/// close of the last window, which SDL reports right after its close request) on the desktop
/// closes the main window the same way; the handler runs at most once per drain of the event
/// queue, and not at all once a quit was requested. A detached window without a handler is
/// destroyed. Creating a detached window throws std::runtime_error (and Context rolls it back)
/// if the renderer cannot claim it.
///
/// Environment (smoke tests): WIDGETBOX_APP_HEADLESS=1 forces headless;
/// WIDGETBOX_APP_SMOKE_ITERATIONS=N makes run() call iterate(false) N times and return 0.
/// WIDGETBOX_APP_A11Y_CHECK=1 installs an internal accessibility bridge (before the native one,
/// which then is not installed) with the screen reader marked active, and walks every window's
/// accessibility tree at each accessibility flush that has events, and once more at the end:
/// after the smoke iterations, or when iterate() first returns false. Every node that is
/// focusable or lists an action must have a name and a role other than Generic; each one that
/// does not is logged once with SDL_LogError as `"wb::App: a11y: <role> at <path> has no name"`
/// ("has no role" for a named Generic node; `<path>` is the role and name, or [index], of each
/// node from the window's root), and the exit code becomes 3 (run() returns it; an app driving
/// iterate() itself must read the log).
///
/// The first quit wins: a later quit() (or a main-window close, or SDL_EVENT_QUIT) does not change
/// the exit code already requested.
///
/// The main window (window()) belongs to the App: never destroy it with Context::destroyWindow.
///
/// SDL: the constructor initializes the video and gamepad subsystems. The destructor quits only
/// those, then calls SDL_Quit only if no subsystem is left (SDL_WasInit(0) == 0), so a host that
/// also initialized SDL itself (audio, say) keeps its subsystems. SDL_Quit resets every SDL hint:
/// a hint set before the App (such as SDL_HINT_VIDEO_DRIVER) is gone after the App is destroyed
/// unless another subsystem kept SDL alive.
///
/// A headless App on the desktop starts SDL's video on the driver "offscreen", else "dummy", else
/// the one SDL picks itself. SDL_HINT_VIDEO_DRIVER is set for that alone and unset afterwards, so a
/// later App that is not headless gets the real driver. A driver that was chosen is kept: the hint,
/// SDL_VIDEO_DRIVER or SDL_VIDEODRIVER in the environment, or video that is up already. Without a
/// display the App has nothing of the user's desktop: the clipboard is its own, the one display is
/// made up (1024x768 at scale 1), the system's appearance is unknown and no input method takes part.
/// Its windows have no system handle either, so on Windows and macOS a screen reader finds nothing in it;
/// on Linux the accessibility bridge does not need one and still runs. Gamepads work, except that on macOS
/// those that come through the system's GameController framework, and changes of the reduced motion
/// setting, may not arrive (the offscreen driver does not run the system's event loop).
/// Phones keep their one driver.
///
/// Display sleep: the App lets the display sleep and the screen saver start, unless
/// AppOptions::keepAwake or setKeepAwake asks otherwise. (SDL alone keeps the display on for every
/// app, and so did earlier versions of WidgetBox.) A host that set SDL_HINT_VIDEO_ALLOW_SCREENSAVER itself
/// before the App keeps its choice until setKeepAwake is called.
///
/// IME: the App sets SDL_HINT_IME_IMPLEMENTED_UI=composition before SDL_Init, so TextField draws
/// the composition inline and the OS draws only the candidate list. This replaces a value set
/// earlier with SDL_SetHint (the SDL_IME_IMPLEMENTED_UI environment variable still wins). Windows
/// honours it fully; on X11 and Wayland it depends on the IME framework; on Android and iOS the
/// soft keyboard decides (see sdl3::Platform).
///
/// Back button: on Android the App sets SDL_HINT_ANDROID_TRAP_BACK_BUTTON=1 before SDL_Init, so
/// Back arrives as Key::Back. A Back that no widget handles emits Window::backRequested; the App
/// listens on the main window and on every detached window with its own OS window (floating
/// fallback windows get no SDL key events) and calls the Back handler (setBackHandler) with the
/// window the Back came from. With no handler, or one
/// that returns false, it runs the system action: on Android SDL_SendAndroidBackButton(), which
/// either finishes the activity (then SDL_EVENT_QUIT arrives) or, on Android 12+ for a root
/// activity, moves the task to the background (then the lifecycle events arrive and the App stays
/// alive); elsewhere nothing.
///
/// Lifecycle (phones): SDL delivers its lifecycle events only to event watches
/// (SDL_SendAppEvent runs the watches and never queues the event), so the App's event watch
/// handles them; the loop's drain ignores any queued copy, and the App sets
/// Platform::setManageLifecycle(false), so each event is applied exactly once:
///   - DID_ENTER_BACKGROUND: Context::suspend(), the renderer is paused (it acquires, records
///     and submits nothing) and the App waits for the GPU to go idle. On the UI thread, while
///     the App is idle, all of this is done before the watch returns, which iOS requires: no GPU
///     work once DID_ENTER_BACKGROUND has been handled.
///   - WILL_ENTER_FOREGROUND: the renderer is unpaused, then Context::resume(). (On Android a window
///     gets a new surface. One that has no native window yet is drawn once it has.)
///   - DID_ENTER_FOREGROUND: a redraw is requested. TERMINATING: quit(0).
///   - LOW_MEMORY: Context::trimMemory() (text layouts, unused glyph pages, reloadable image
///     copies, the renderer's layer textures; see context.hpp), logged at INFO as "wb::App: low
///     memory, freed <n> bytes (text <n>, glyphs <n>, images <n>, renderer <n>)" and kept for
///     lastTrim(); the next frame is requested unless suspended. A texture whose reload later
///     fails is logged once as a WARN ("wb::App: texture <id> could not be reloaded; it is blank").
///     On Android SDL 3.4.18 reports every onTrimMemory as LOW_MEMORY, whatever its level,
///     including the UI_HIDDEN of each trip to the background (HOME): the App trims every time.
///   - WILL_ENTER_BACKGROUND (iOS: Control Centre, an incoming call): only the lifecycle
///     handler is called; rendering stays allowed.
/// Then the lifecycle handler (setLifecycleHandler) runs, and for WILL_ENTER_FOREGROUND,
/// DID_ENTER_FOREGROUND and TERMINATING the wake event is pushed, so a blocking iterate() returns
/// to draw or quit. For WILL_ENTER_BACKGROUND and LOW_MEMORY it is pushed when the handler started a
/// timer or an animation that is due before what the App waits for, and for WILL_ENTER_BACKGROUND also
/// when it asked for a redraw.
/// Such an event raised while the App is busy (inside its own processEvent, update, render or
/// show step, or a live-resize frame) only pauses the renderer at once (DID_ENTER_BACKGROUND) and
/// waits for the GPU before the watch returns (not inside a frame, see below), pushes the wake event
/// and is applied at the end of that iterate() (or by the next one, when raised outside iterate()).
/// One raised on another thread pauses the renderer the same way but does not wait for the GPU
/// (phones raise theirs on the UI thread), pushes the wake event and is applied at the start of the
/// next iterate(). Events apply in the order they were raised: one on the UI thread while the App is
/// idle first applies every deferred one.
/// On Android, do not pump SDL events in an update handler, an event handler or any other callback of
/// the App either. The GPU is idle then, but SDL's pump stops inside the handler until the app is
/// back, and the rest of the event waits for the handler: until then the lifecycle handler has not
/// had DidEnterBackground (state that it saves is lost when the system ends the process meanwhile),
/// and on Vulkan the windows' surfaces are not let go of. (An iterate() in there applies it at once.)
/// On phones, do not run the App's loop, or pump SDL events, from a scene's callback (prepare, record,
/// deviceLost), to load something, say. A background event that comes in there finds the frame
/// around it open:
///   - iOS: the watch returns with the GPU not idle, and the frame is submitted in the background,
///     for which the system may end the app.
///   - Android: SDL's pump stops inside the callback until the app is back, with the frame open; on
///     Vulkan the windows' surfaces are not let go of meanwhile.
/// An iterate() in there applies no lifecycle event and, while one waits, draws no further frame. The
/// renderer is paused at once all the same, and the event is applied when the outer iterate() has
/// finished its frame (or by the next one, when the frame threw). So a callback must not loop until
/// suspended() either: it would never end.
/// While suspended no frame is rendered or counted, and the update handler is not called.
///
/// A window on the screen that did not get a frame (it had no swapchain image, or Android gave it
/// another surface) gets the next one, which the App asks for by itself, also while the UI is still:
/// at once, then less and less often, down to four times a second. On SDL's renderer this holds as
/// far as SDL reports it: it does not when a frame that had an image was not presented after all.
/// One whose swapchain or surface stays away for three frames is logged once; on SDL's renderer only
/// when SDL gives an error, not when an image is merely missing.
///
/// GPU device loss: SDL_GPU reports none, so the App counts the renderer's consecutive failed
/// frames (Renderer::consecutiveFrameFailures(), see "Device loss" in sdl3.hpp) on every
/// iterate(). While the count rises it requests a redraw, so an idle UI keeps detecting. After 3
/// failed frames it calls Context::deviceLost() and Renderer::recreateDevice(); on success
/// Context::resume() re-creates every texture (the font atlas included) and the lifecycle handler
/// receives DeviceReset. A failed attempt is retried 1 s later, also while the UI is idle (the
/// loop's wait is capped at the next attempt). After 5 attempts with no frame submitted on a new
/// device (failed re-creations, or devices that fail every frame) iterate() throws
/// std::runtime_error("wb::App: the GPU device was lost and could not be re-created: " + the
/// renderer's error text), which is SDL_GetError() with SDL's renderer. While suspended (or the
/// renderer is paused) no attempt is made and the loop is not woken for one; recovery continues
/// after the app returns to the foreground. A frame whose scene threw does not stop the recovery:
/// the scene's exception leaves that iterate(), and an App that gives up in it says so in the next.
/// (Such a frame also counts as failed when the device turns out to be lost.) On Vulkan
/// (widgetbox/app_vulkan.hpp) a lost device is known at once, without 3 failed frames.
/// External textures after DeviceReset: each one was created on the destroyed device. Drop the
/// old handles and never call SDL_ReleaseGPUTexture on them (their device is gone). For each id
/// still in use, create a new texture on renderer()->device() and call
/// renderer()->setExternalTexture(id, newTexture); until then the id is skipped like an unbound
/// id (see "External textures" in sdl3.hpp).
///
/// The first frame submitted (the first one frameCount() counts) is logged once, at INFO in
/// SDL_LOG_CATEGORY_APPLICATION: "wb::App: first frame <w>x<h> px" (the main window's size in
/// pixels). Submitted is not shown: on the desktop that frame renders while the main window is
/// still hidden (the App shows it right after), and a headless App has no renderer at all.
///
/// UI thread only, except context().post().
class App {
public:
    /// Throw std::runtime_error with SDL_GetError() if SDL, the window or (unless headless) the GPU
    /// device or its claim of the window fails, and whatever AppOptions::renderer or the renderer
    /// that it made throws. Then the App's windows are gone, SDL's subsystems and hints are as they
    /// were (all hints are reset if nothing else kept SDL up), and another App may be made.
    ///@{
    explicit App(std::string title, Size size = {960, 640});
    explicit App(AppOptions options);
    ///@}
    /// Teardown order: the Context, then the renderer, then the platform, then SDL (see above).
    ~App();
    App(const App&) = delete;
    App& operator=(const App&) = delete;

    /// The App's Context, and its main window.
    ///@{
    Context& context();
    Window& window();
    ///@}

    /// while (iterate(true)) {}; returns the exit code given to quit().
    int run();
    /// One loop step (see Loop step in the class description). Returns false once quit() has
    /// been called.
    bool iterate(bool mayBlock);
    /// UI thread only; from other threads use context().post([&] { app.quit(); }). The first quit
    /// wins.
    void quit(int exitCode = 0);

    /// Whether presented frames wait for the display's refresh (default true). Off uses the
    /// lowest-latency way to present that the device supports, and stays on vsync when it has none:
    /// vsync() returns what is in use (sdl3::Renderer::vsync; a headless App, which presents
    /// nothing, returns what was asked). It applies to every window, also one opened later, and
    /// survives a GPU device loss. Without vsync an animating app draws as fast as it can: set a
    /// frame limit too.
    ///@{
    void setVsync(bool on);
    bool vsync() const;
    ///@}
    /// The most frames per second the App renders; 0 (the default) is no limit, and so is a
    /// negative or non-finite value. The loop sleeps until the next frame is due, but handles input,
    /// posts and timers as they arrive. An idle app still renders nothing, and the first frame after
    /// a pause is not held back. Live-resize frames and the first frame of a newly shown window
    /// ignore the limit.
    ///@{
    void setFrameLimit(double fps);
    double frameLimit() const;
    ///@}
    /// Whether every iterate() draws a frame, for a game whose picture always moves, rather than
    /// only when the UI asks for one (default false). vsync and setFrameLimit hold the frames
    /// back; with neither (vsync off, or headless) the App draws as fast as it can. The loop waits
    /// as for a still UI while no window is visible, while suspended or while the renderer is
    /// paused, and asks for no frame after quit(). Turning it on also ends a wait of the loop that
    /// is going on. UI thread only, from any handler.
    ///@{
    App& setContinuous(bool on);
    bool continuous() const;
    ///@}
    /// Sets the one handler for the game's own step, replacing any earlier one; null removes it.
    /// It runs before every Context::update, so what it changes in the UI shows in the same frame:
    /// once in each iterate(), also one that draws nothing (input arrived, or the frame limit's next
    /// frame is not due), and in each live-resize frame, where it runs inside SDL's event watch.
    /// Never while suspended(). It may do what any handler may: replace or remove itself, quit, open
    /// and close windows.
    ///
    /// `dt` is the real time in seconds since its last call, 0 at the first one: a handler set where
    /// there was none starts at 0, a replacement goes on where the old one was. The calls' dt add up
    /// to the real time without the time spent suspended (counted from when the system said so),
    /// also when a call throws. **Clamp it** if the game's step cannot be long: the loop
    /// sleeps while no window is visible (minimised, say) and, when not continuous, while the UI is
    /// still, and the next dt is all of that time.
    ///
    /// An exception leaves iterate(), before that step's Context::update; the events, posts and
    /// time it had not seen are for the next iterate(), which does not wait. While every step
    /// throws, iterate() waits up to 16 ms between them, or until an event. An exception from a
    /// live-resize frame is rethrown by the next iterate().
    App& setUpdateHandler(std::function<void(double dt)> handler);
    /// Sets the one filter that sees SDL's events before the UI does, replacing any earlier one;
    /// null removes it. It returns true to keep an event from the UI (a click that hits something in
    /// the game's world, a key the game takes). It is asked once for each event that
    /// iterate() drains, in order, except the lifecycle events (setLifecycleHandler),
    /// SDL_EVENT_QUIT and the Platform's wake event. Coordinates are SDL's (SDL window units), and the
    /// mouse events SDL makes from touches and pens, which the UI ignores, come too.
    ///
    /// Only input can be kept: `true` counts for keyboard, text, mouse, touch, pen and gamepad
    /// events and is ignored for every other one (a resize, a close, a gamepad that is plugged in).
    /// **Releases cannot be kept either**, or the UI could stay pressed, or repeat for ever, after a
    /// press that it did see. The filter sees them, but its answer is ignored for a key, a mouse
    /// button, a finger, a pen (or its button) or a gamepad button going up, a cancelled finger, every
    /// value of a stick's or trigger's axis below 0.35 of its range (there the UI lets go of it, so
    /// a stick held just off its centre reaches the UI all the time), a pen leaving and an empty
    /// text composition. The release of a press that was kept does nothing in
    /// the UI: it presses, clicks and repeats nothing.
    ///
    /// Kept input still counts for the input family and the active gamepad, as if the UI had got
    /// it (Context::inputFamily): a game that keeps the pad's buttons shows the pad's ButtonPrompts.
    /// Nothing else in the UI follows it.
    ///
    /// Typed text is an event of its own: a kept SDL_EVENT_KEY_DOWN still types its
    /// SDL_EVENT_TEXT_INPUT into a focused field, unless that is kept too.
    ///
    /// Hover follows the motion that the UI gets. When the pointer goes from a button to the game's
    /// own area and the motion there is kept, the button stays hovered (and may show its tooltip).
    /// So let motion through and keep only the presses and the wheel: over no widget it ends the
    /// hover and does nothing else. Keep it while the game has the pointer to itself, such as in
    /// SDL's relative mouse mode.
    ///
    /// It runs before the update handler and outside Context::update, and may replace or remove
    /// itself (from the next event on), quit, close windows and push events, which come after those
    /// already queued. The event and its text are valid during the call only. When it throws, the UI
    /// gets the event, as if the filter had returned false, the filter is asked about the rest of
    /// the drain as usual, and iterate() then throws the exception (the first one; a later one of
    /// that drain is logged), before the update handler and Context::update.
    App& setEventFilter(std::function<bool(const SDL_Event&)> filter);
    /// Whether the app is in the background: from DidEnterBackground to WillEnterForeground
    /// (phones), as applied (see "Lifecycle" above). The lifecycle handler sees true in the first
    /// and false in the second.
    bool suspended() const;
    /// Keeps the display on and the screen saver away while true (default false; see "Display
    /// sleep" above): for a film or a game played with a gamepad. keepAwake() returns what is in
    /// use, so it is true under a host's own SDL_HINT_VIDEO_ALLOW_SCREENSAVER=0 too.
    ///@{
    void setKeepAwake(bool on);
    bool keepAwake() const;
    ///@}

    /// Phones: locks the app to portrait or landscape, or allows every orientation, from now on
    /// (the system turns the app at once if it has to; the new size arrives as any other). Until
    /// it is called, the package's own setting applies (wb_add_app's ORIENTATIONS). On the
    /// desktop it does nothing. The systems' own limits: iOS allows only the orientations the
    /// package lists, and iPads in multitasking and large-screen Android devices may ignore the
    /// request.
    void setOrientation(ScreenOrientation o);

    /// Sets the one handler for an unhandled Back (see above), replacing any earlier one; null
    /// removes it. It receives the window the Back came from (the main window or a detached one)
    /// and returns whether it handled it.
    App& setBackHandler(std::function<bool(Window&)> handler);
    /// Sets the one handler called on the UI thread exactly once per lifecycle event, after the App
    /// applied it (see above), replacing any earlier one; null removes it. On the synchronous path
    /// it runs inside SDL's event watch, holding SDL's watch lock: it must not block on (wait for)
    /// a thread that calls context().post() or pushes SDL events, because that thread waits for the
    /// watch lock, which is a deadlock. Save state synchronously, or hand the work off without
    /// waiting for it. Nor should it run iterate(), pump SDL events or call SDL's gamepad functions
    /// there on a phone: they take SDL's gamepad lock, and Android gives gamepad input on another
    /// thread, which holds that lock and waits for the watch lock. An exception from it never
    /// unwinds through SDL: the next iterate() rethrows it (or ~App logs it).
    App& setLifecycleHandler(std::function<void(Lifecycle)> handler);
    /// Whether SDL_GetPlatform() is "Android" or "iOS". On a phone the App starts with the Touch
    /// input family (Context::inputFamily); elsewhere it starts as KeyboardMouse.
    bool mobile() const;
    /// Whether detached windows get OS windows of their own (false on phones: they float inside
    /// the main window).
    bool supportsMultipleWindows() const;

    /// Loads a theme file (see ThemeFile) and makes it the Context's theme. Empty callbacks in
    /// `options` are filled in:
    ///   - read: sdl3::readFile capped at options.maxFileBytes, which also reads Android APK
    ///     assets and iOS bundle resources by relative path (putting the files there is the app's
    ///     job);
    ///   - loadFont: FontSystem::addFont when wb::text is the Context's font provider (checked at
    ///     each call); otherwise, or when the font is rejected, it returns a Warning, which is
    ///     located at the `@font` and reaches ThemeFile::diagnostics() and onDiagnostics.
    /// The diagnostics are logged (SDL_LogError for an Error, SDL_LogWarn for a Warning, in
    /// SDL_LOG_CATEGORY_APPLICATION, as ThemeDiagnostic::format()) each time onDiagnostics would
    /// fire (once per distinct content), then options.onDiagnostics is called if set.
    /// On phones (mobile()) watch is forced off: there is no hot reload.
    /// The App owns the ThemeFile until unloadTheme, or destroys it right before the Context.
    /// Each call loads another file; the last one loaded is the Context's theme.
    ThemeFile& loadTheme(std::string path, ThemeFileOptions options = {});
    /// Removes a ThemeFile that loadTheme returned and destroys it: its poll timer is cancelled
    /// and its textures are destroyed. If its theme is the Context's theme, the Context first
    /// gets the default theme (themes::dark(), as Context::setTheme(nullptr)); set another theme
    /// first to choose. While the Context follows the system appearance with themes other than
    /// the file's (the file stayed current because the appearance was Unknown), it gets the
    /// followed theme for the appearance instead (the dark one while Unknown) and keeps
    /// following. A widget scoped with Widget::setTheme(file.theme()) keeps that theme,
    /// whose skins then name destroyed textures (they draw nothing): replace it first. Returns
    /// false, doing nothing, when `file` is not one this App owns. May be called from the file's
    /// own `reloaded` slots and onDiagnostics (`file` is destroyed on return), except during the
    /// first parse inside loadTheme: the App does not own the file until loadTheme returns, so
    /// unloadTheme returns false there.
    bool unloadTheme(ThemeFile& file);
    /// Follows the system dark or light appearance with two loaded theme files:
    /// Context::followSystemAppearance({dark.theme(), light.theme(), transitionSeconds}). A
    /// reload keeps the files' theme objects, so a reloaded file stays followed. A later
    /// loadTheme or Context::setTheme stops following (it sets a theme explicitly), so load every
    /// file first, then call this. unloadTheme of a file whose theme the Context follows (by this
    /// call or Context::followSystemAppearance) stops following, keeping the current theme unless
    /// it was the file's; unloadTheme of a current file that is not followed keeps following.
    void followSystemAppearance(ThemeFile& dark, ThemeFile& light, float transitionSeconds = 0.25f);

    /// The SDL3 platform backend the App created and owns.
    sdl3::Platform& platform();
    /// The desktop file system (an sdl3::FileSystem, created on the first call); every call
    /// returns the same instance. File dialogs take it (see file_dialog.hpp). Its native dialogs
    /// follow AppOptions::nativeFileDialogs; a headless App never turns them on.
    std::shared_ptr<wb::FileSystem> fileSystem();
    /// The child-process launcher (an sdl3::ProcessLauncher, created on the first call); every
    /// call returns the same instance. supported() is false on Android and iOS.
    std::shared_ptr<wb::ProcessLauncher> processLauncher();
    /// SDL's renderer. Null when headless, and when AppOptions::renderer made another one.
    sdl3::Renderer* renderer();
    /// Number of frames the App rendered: frames with a redraw requested while the Context was
    /// not suspended, each painted and handed to the renderer (Context::render), including
    /// live-resize watch frames. A counted frame may still not reach the screen (a headless App,
    /// a hidden or minimized window, a paused or failing renderer).
    std::uint64_t frameCount() const;
    /// What the last LOW_MEMORY's Context::trimMemory() freed (all zero before the first). Set
    /// before the lifecycle handler receives LowMemory.
    MemoryTrimReport lastTrim() const;

private:
    /// @cond WB_INTERNAL
    friend struct detail::AppAccess;
    /// @endcond
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// @}

}  // namespace wb
