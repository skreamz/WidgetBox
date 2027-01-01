// SDL3 backend for WidgetBox. Includes <SDL3/SDL.h>.
#pragma once

#include <cstddef>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>

#include "widgetbox/backend.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/file_system.hpp"
#include "widgetbox/process.hpp"
#include "widgetbox/theme_file.hpp"  // kDefaultMaxFileBytes

namespace wb::native {
class Platform;
}

namespace wb::sdl3 {

/// @addtogroup app
/// @{

/// Factor that converts SDL window coordinates to platform logical units
/// (physical pixels / dpiScale): pixelDensity / displayScale. Returns 1 if either value is
/// not finite and > 0.
float toLogicalFactor(float pixelDensity, float displayScale);

/// Safe-area insets in platform logical units from SDL_GetWindowSafeArea's rect `safe`:
/// {safe.x, safe.y, windowW - (safe.x + safe.w), windowH - (safe.y + safe.h)}, each multiplied
/// by `toLogical` and clamped to >= 0. windowW and windowH are SDL_GetWindowSize's (window
/// coordinates, the space of the safe rect), never the size in pixels: on iOS points and pixels
/// differ. Zero insets for a safe rect with w <= 0 or h <= 0, or a non-finite factor.
Insets safeInsetsFromRect(int windowW, int windowH, const SDL_Rect& safe, float toLogical);

/// The system's dark or light appearance from SDL_GetSystemTheme(): LIGHT is Light, DARK is Dark,
/// anything else Unknown. SDL reports it on every platform, so it is applied here rather than by
/// widgetbox::native: wb::App sets it at startup, and Platform::processEvent on
/// SDL_EVENT_SYSTEM_THEME_CHANGED (Context::setSystemAppearance). An embedded host calls
/// ctx.setSystemAppearance(appearanceFromSdl(SDL_GetSystemTheme())) once at startup.
Appearance appearanceFromSdl(SDL_SystemTheme theme);

/// The user's languages from the system (SDL_GetPreferredLocales), best first, as tags such as
/// "fr-CA" or "fr"; empty when the system does not tell. For choosing which texts to give
/// Context::setStrings (Strings::setLanguage takes such a tag): the library never switches by
/// itself. The call can be slow, so ask once, and again on SDL_EVENT_LOCALE_CHANGED. UI thread only.
std::vector<std::string> preferredLanguages();

/// Reads a whole file through SDL_IOFromFile: a plain path on the desktop, and on Android and
/// iOS also an APK asset or bundle resource by relative path. nullopt when it cannot be read,
/// when SDL_GetIOSize does not know its size or it is larger than maxBytes, or when it is not a
/// regular file (SDL_GetPathInfo, checked before opening, so a FIFO never blocks; on Android and
/// iOS a path SDL_GetPathInfo does not know is still tried, as an asset or bundle resource).
/// On the desktop a relative path the working directory does not hold is tried again under
/// SDL_GetBasePath() (the executable's directory, where wb_add_app copies its ASSETS); absolute
/// paths, Android and iOS are unchanged.
/// App::loadTheme's default ThemeFileOptions::read, capped at ThemeFileOptions::maxFileBytes.
std::optional<std::string> readFile(const std::string& path, std::size_t maxBytes = kDefaultMaxFileBytes);

/// Writes the whole file through SDL_IOFromFile(path, "wb"): plain paths and, on Android,
/// content:// URIs (what a system picker answers). It replaces any existing contents and creates
/// no folder. Not atomic: a failure part-way can leave a partial file. Returns false on any
/// failure (SDL_GetError has the reason).
bool writeFile(const std::string& path, std::span<const std::byte> data);

/// The window icon for every window wb::sdl3::Platform creates from now on: a PNG in static storage
/// (wb_add_app(ICON) registers one before main). nullptr or size 0 clears it. Any thread before the
/// App exists; the host thread after. Platform decodes the PNG once, on the first window it
/// creates (SDL_LoadPNG_IO), and calls SDL_SetWindowIcon on each window; a PNG that fails to
/// decode logs once (SDL_LogWarn) and windows get no icon. wb_add_app never registers one on
/// Android or iOS (their icons come from the package).
void setAppIcon(const unsigned char* png, std::size_t size);

namespace detail {
class GpuCore;
class ContextLink;
class PickerImpl;
class SceneHost;
struct PickerAnswer;
struct PlatformAccess;  // for wb::App and the tests (src/sdl3/platform_access.hpp)
struct RendererAccess;  // likewise (src/sdl3/renderer_access.hpp)
}  // namespace detail

/// Pointer id bits for touch and pen streams (see the conventions in event.hpp).
inline constexpr std::uint64_t kTouchPointerBit = 1ull << 63, kPenPointerBit = 1ull << 62;

/// What translateEvent needs to know about the window an SDL event belongs to.
struct WindowInfo {
    WindowId id;
    float toLogical;   ///< SDL window coordinates -> platform logical units
    Size logicalSize;  ///< the window's size in platform logical units
};

/// A translated event and the window it is for.
struct Translated {
    WindowId window;
    Event event;
};

/// Pure SDL event -> WidgetBox event mapping; it makes no SDL calls. `lookup` maps an SDL window id
/// to its WindowInfo (nullopt: unknown window, the event is dropped). lookup(0) means "the window
/// that receives gamepad events". Returns nullopt for events with no mapping, for events of
/// unknown windows, and for mouse or touch events SDL synthesizes from touch, pen or mouse
/// (SDL_TOUCH_MOUSEID, SDL_PEN_MOUSEID, SDL_MOUSE_TOUCHID, SDL_PEN_TOUCHID). SDL's drop events
/// (BEGIN, POSITION, FILE, TEXT, COMPLETE) become OsDropEvents (Begin, Move, File, Text,
/// Complete) with positions scaled like mouse positions and a null data as ""; a drop event with
/// windowID 0 (an app-level open request, not a drop on a window) is not translated.
std::optional<Translated> translateEvent(const SDL_Event& e,
                                         const std::function<std::optional<WindowInfo>(SDL_WindowID)>& lookup);
/// The Key a keycode stands for, so it follows the user's layout: Unknown for a key without a Key.
/// The keypad's digits and operators are their own keys (Keypad0, KeypadAdd), its Enter is Enter.
/// An ISO keyboard's extra key is NonUsBackslash when the layout gives it no keycode; translateEvent
/// also answers it for that key when the layout prints a character there that has no Key, and it
/// names a modifier key by its place when its keycode has no Key (SDLK_MODE, AltGr's right Alt).
Key keyFromSdl(SDL_Keycode k);
/// KeyEvent::position: the key at this place on a US keyboard, Unknown for a place without a Key.
/// The key beside Enter of an ISO keyboard (SDL_SCANCODE_NONUSHASH) is Backslash, the US key there.
Key positionFromSdl(SDL_Scancode s);
Modifiers modsFromSdl(SDL_Keymod m);
/// Stick clicks, Guide, Misc1 and Touchpad map; the paddles do not (nullopt).
std::optional<GamepadButton> gamepadButtonFromSdl(Uint8 sdlGamepadButton);
/// XBOX360 and XBOXONE: Xbox; PS3, PS4 and PS5: PlayStation; NINTENDO_SWITCH_PRO and the three
/// JOYCON types: Nintendo; everything else (UNKNOWN included): Generic.
GamepadType gamepadTypeFromSdl(SDL_GamepadType t);

/// Where one window's frame is drawn. `width` and `height` are the texture's size in pixels; they
/// (not FrameOutput::pixelSize) set the viewport and clamp the scissor. A null texture skips the window;
/// a zero size draws nothing, but a `clear` target is still cleared. `clear` clears to `clearColor` (even for an empty draw list); otherwise
/// the existing contents are loaded and drawn over.
/// A format ending in _SRGB is supported, but it blends in linear space: opaque colours match a
/// non-sRGB target, translucent ones do not (50% white over black reads 188, not 128).
/// The float formats R16G16B16A16_FLOAT, R32G32B32A32_FLOAT and R11G11B10_UFLOAT get linear light
/// (scRGB-style, BT.709 primaries, before tonemapping) with white at `sdrWhiteScale`, blended in
/// linear light too, as from wb::vulkan; `clearColor` is written as it is given. Float formats with
/// fewer channels are not meant for this: like UNORM ones they get sRGB-encoded values, in the
/// channels they have. HDR10 (PQ) targets are not supported.
/// `sceneTexture` (optional) is what lies behind the window's WidgetBox content, the host's 3D
/// scene say, for backdrop blurs: a texture on the renderer's device with
/// SDL_GPU_TEXTUREUSAGE_SAMPLER, the same size as the target (width x height), sampled 1:1 in window
/// pixels, premultiplied and sRGB-encoded in a non-sRGB format (like an external texture). Here a
/// backdrop's capture starts transparent (never the clear colour, which is not WidgetBox content),
/// then this texture, then the WidgetBox content drawn before the backdrop. Null: the capture holds
/// only WidgetBox content. If the host renders into it in the same command buffer, it does so before
/// Context::render(). Its values count as sRGB-encoded in a float format too: a scene in linear
/// light is encoded first.
struct RenderTarget {
    SDL_GPUTexture* texture = nullptr;
    SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_INVALID;
    std::uint32_t width = 0, height = 0;
    bool clear = false;
    SDL_FColor clearColor{0, 0, 0, 0};
    SDL_GPUTexture* sceneTexture = nullptr;
    /// What SDR white maps to on a float target: the colour value that white is written as, 1 by
    /// default and paperWhiteNits / 80 for an scRGB swapchain. Non-finite or <= 0 means 1. Only
    /// R16G16B16A16_FLOAT, R32G32B32A32_FLOAT and R11G11B10_UFLOAT use it; UNORM and _SRGB targets
    /// do not.
    float sdrWhiteScale = 1.0f;
};

/// How Renderer::createOwning creates its GPU device: `debug` turns on the debug layers, and
/// `driver` names an SDL GPU driver (null lets SDL choose). The driver name is copied.
struct RendererOptions {
    bool debug = false;
    const char* driver = nullptr;
};

/// A custom effect shader for Renderer::registerShader: a fragment shader written against
/// include/widgetbox/shaders/custom_effect.glsl, compiled by the developer to each format. The
/// renderer uses the format its device takes (SPIR-V, else DXIL, else MSL, as for its built-in
/// shaders); only that one needs bytes. MSL is source text (no NUL needed) with the entry point
/// `mslEntry`; SPIR-V and DXIL use "main". The bytes are copied.
struct CustomShaderDesc {
    std::span<const std::byte> spirv, msl, dxil;
    const char* mslEntry = "main0";
};

class Renderer;

/// What a Scene's `record` gets. Valid during the call only.
struct SceneFrame {
    SDL_GPUCommandBuffer* cmd;    ///< the frame's command buffer, with no pass open
    SDL_GPUTexture* color;        ///< the scene image to draw into (Renderer::kSceneFormat)
    std::uint32_t width;          ///< the scene image's width: the window's, in pixels
    std::uint32_t height;         ///< the scene image's height
    WindowId window;              ///< the window the scene lies under
    Renderer& renderer;           ///< the renderer that draws it (worldTexture, device)
};

/// A picture an app draws under a window's UI with SDL_GPU itself: a game's 3D world
/// (Renderer::setScene, owning mode only). The renderer owns the image, at the window's size in
/// pixels, shows it 1:1 from the window's top left, over opaque black, and gives it to the
/// window's backdrop blurs. The app brings its own depth buffer and multisampling.
///
/// The image is R8G8B8A8_UNORM (Renderer::kSceneFormat) and holds sRGB-encoded colour. Its colour
/// is shown as it is, whatever its alpha.
///
/// Order in a frame, inside Renderer::render() (so inside Context::render()):
///   1. `prepare` of every window with a scene, before the command buffer exists;
///   2. the texture uploads, then the world screens (Renderer::setWorldScreen);
///   3. `record` of every window that got a swapchain image;
///   4. the windows' UI, with their effects and backdrop blurs.
/// So the scene, the world screens in it and the blurs over it all show this frame.
///
/// `prepare` and `record` run on the thread that calls render(). What they may do with the
/// renderer (`deviceLost` runs outside a frame: see there):
///   - setScene, setWorldScreen and removeWorldScreen, also for their own window. A removed or
///     replaced scene's callbacks are not called again, and are destroyed at the end of the frame
///     at the latest. A new scene or world screen starts in the next frame. In this one, a window
///     whose scene was removed in `prepare` shows black under the UI. One whose scene was replaced
///     there shows the last frame's picture again, or black when it has none at this size. After
///     either in `record` the image is shown as it is by then.
///   - In `prepare`: createTexture, updateTexture and destroyTexture, normally through the
///     Context. The new pixels are in this frame. In `record` they are safe too, but the pixels
///     come in the next frame, a destroyed texture is no longer drawn in this one, and creating a
///     texture, with SDL_CreateGPUTexture too, may submit while the command buffer is open (see
///     "Frame order" at Renderer): do that in `prepare`.
///   - Context::destroyWindow, which waits for the end of Context::render().
///   - releaseWindow. From `record` the window stays claimed until the frame is submitted, so do not
///     destroy its SDL window before render() has returned. (Context::destroyWindow sees to that.)
///   - Not: Context::update, paintWindow, prepareFrame or render, claimWindow, setVsync,
///     recreateDevice, registerShader, releaseShader, or destroying the renderer. A nested
///     render() draws nothing, and claimWindow, setVsync and recreateDevice fail; each sets
///     SDL_GetError().
///
/// An exception from `prepare` leaves render() at once: nothing of the frame is drawn. After one
/// from `record` the rest of the frame is still drawn and submitted, with the scene image as
/// `record` left it, and then render() throws it (the first one, when two scenes throw). `record`
/// must end every pass it began before it throws, as before it returns. Either way the next frame
/// is an ordinary one; ask for it with Context::requestRedraw. (wb::App does not: iterate() passes
/// the exception on. A next frame comes by itself when the App is continuous (setContinuous), when a
/// window had missed its picture before or its surface was just replaced, when the callback ran
/// iterate(), and when `prepare` threw with the device lost, which is then made again.)
struct Scene {
    /// Called every frame, before the command buffer is acquired, with the scene image's size:
    /// create and resize depth buffers and other textures here. Also in a frame whose window then
    /// gets no swapchain image (a minimised one). Not for a window without an area, and not while
    /// its scene image cannot be made (out of memory, or a window wider or taller than 16384 pixels):
    /// neither `prepare` nor `record` is called then, the UI is drawn over black, and the log gets
    /// one error. Every frame tries again. May be empty.
    std::function<void(std::uint32_t width, std::uint32_t height)> prepare{};
    /// Draws the scene into SceneFrame::color. Required. The image still holds what the last frame
    /// drew, or black when it is new: begin with a clear, or leave it to show the same again.
    std::function<void(const SceneFrame&)> record{};
    /// The device is about to be destroyed (Renderer::recreateDevice), and with it everything that
    /// was made on it. It still exists and is idle during the call, so release those objects here,
    /// or at least forget them; Renderer::device() is the old device. `prepare` then comes with the
    /// new one. An exception is logged and dropped. May be empty. Not called when the renderer is
    /// destroyed: the callbacks themselves are, while the device still exists.
    ///
    /// Windows may be opened and closed here. Context::destroyWindow does not wait (unless
    /// recreateDevice was called from one of the Context's own handlers): the window, this scene's
    /// too, is released and gone when it returns, and the re-creation goes on without it. A window
    /// claimed here (claimWindow) and setVsync take effect on the new device. The scenes and world
    /// screens may change as in `prepare`; a scene removed here before its own deviceLost ran gets
    /// none. Still not: recreateDevice, which fails, render, which draws nothing, and destroying the
    /// renderer.
    std::function<void()> deviceLost{};
};

/// SDL_GPU renderer. Vertex colours and RGBA8 textures follow the alpha contract in backend.hpp;
/// RGBA8 textures are premultiplied on upload and blended with ONE, ONE_MINUS_SRC_ALPHA.
///
/// Borrowing mode (createBorrowing): the host owns the device, the command buffer and the frame.
/// Per frame the host calls beginFrame(cmd) and setTarget() for each window to draw, then
/// Context::render(), which calls render(). render() records one copy pass (texture uploads and
/// geometry), then per targeted window its offscreen effect passes (layers, spreads and
/// backdrop captures, each a render pass of its own into a pooled texture) and one render pass
/// into its target, all into `cmd`; it never acquires a swapchain
/// texture or submits. No pass may be open on `cmd` when render() runs. Afterwards the command
/// buffer and the targets are forgotten, so every frame needs a new beginFrame() and setTarget().
/// render() without beginFrame() records nothing and drops the targets, but keeps the texture
/// uploads queued for the next frame. beginFrame(cmd) must be followed by Context::render() in the
/// same frame: while the Context is suspended or device-lost its render() never reaches the
/// renderer, so the host skips beginFrame() then. A command buffer left over from such a frame
/// would make the next frame's texture creation log the frame-order message below. The host submits `cmd`; textures and buffers stay alive
/// for command buffers in flight.
///
/// Frame order (borrowing mode): Context::update() -> Context::prepareFrame() -> acquire `cmd` ->
/// the host's own passes -> beginFrame(cmd) -> setTarget() -> Context::render() -> submit `cmd`.
/// Painting can create textures (a new glyph atlas page, say) through createTexture(), which calls
/// SDL_CreateGPUTexture. On Vulkan that submits an internal command buffer and can defragment
/// memory that textures referenced by `cmd` use, so no texture may be created while `cmd` is open.
/// prepareFrame() paints every window, which runs the font provider's beginFrame() (atlas
/// eviction) and creates every texture the frame needs, before `cmd` exists, the offscreen layer
/// textures included (prepareFrame(), sized by each window's pixel size); render() after it paints
/// nothing and creates no texture. A prepared frame is discarded, and render() then paints
/// with `cmd` open, by anything that changes the frame between the two calls: Context::update(),
/// creating or destroying a window, Window::resize() or setDpiScale(), setUserScale(), setTheme(),
/// setFontProvider(), suspend() or deviceLost() (see Context::prepareFrame). Hosts make those calls
/// before prepareFrame(). Hosts that call only Context::paintWindow() instead
/// must call ctx.fonts().beginFrame() once per frame first, and paint before acquiring `cmd`.
/// The old order (beginFrame(cmd) -> Context::render() with no prepareFrame()) still works: a
/// texture created while `cmd` is open is still created, so the frame draws, but the renderer
/// logs one SDL_LOG_CATEGORY_GPU message naming Context::prepareFrame(), once per renderer. It is
/// logged with SDL_LogError, so SDL shows it under its default log priorities. render() itself (the
/// recording) creates only buffers, transfer buffers and pipelines, which never submit, and offscreen
/// layer textures only for a frame prepareFrame() did not see (or a target whose size differs from
/// the window's pixel size), counted in Stats::layerTexturesCreated.
/// Owning mode is not affected: it acquires its command buffer only inside render(), after painting.
///
/// Owning mode (createOwning): the renderer creates the SDL_GPUDevice and owns the whole frame.
/// The host registers each SDL window with claimWindow(); render() then acquires one command
/// buffer, acquires the swapchain texture of every claimed window named by a FrameOutput (a null
/// texture, such as a minimized window, skips that window), clears it to opaque black, records the
/// frame (its Scene under the UI, when it has one) and submits (also when no window was acquired,
/// so queued uploads still land). Presentation is SDR with VSYNC (setVsync) through a non-sRGB
/// swapchain. beginFrame() and setTarget() are ignored.
/// Textures are created when Context calls createTexture(), before render(), and the offscreen
/// layer textures at the start of render(), before it acquires; render() itself never creates a
/// texture between acquiring the command buffer and submitting it (save a backdrop's capture
/// texture when the swapchain's size differs from the window's pixel size: counted growth in
/// Stats::layerTexturesCreated), because on Vulkan
/// SDL_CreateGPUTexture submits an internal command buffer that can trigger memory defragmentation.
///
/// External textures: a host (an editor viewport, say) can render into its own SDL_GPUTexture
/// and have widgets draw it with Painter::image, under an id from registerExternal().
///   - Requirements: the texture is created on device(), as a 2D texture with
///     SDL_GPU_TEXTUREUSAGE_SAMPLER. It is sampled in TextureRGBA mode, the same as the renderer's
///     own RGBA8 textures after upload, so its contents must be premultiplied and sRGB-encoded,
///     in a non-sRGB format (R8G8B8A8_UNORM, say). If the host renders into it in the same
///     command buffer, it must do so before Context::render(); SDL_GPU orders the passes within
///     one command buffer.
///   - Destruction rule (except after a device re-creation: see the last item): before
///     SDL_ReleaseGPUTexture, the host calls ctx.destroyTexture(id) (or
///     setExternalTexture(id, nullptr) to keep the id). Frames already submitted are safe,
///     because SDL defers the release until they finish. Releasing a texture that is still bound
///     and then rendering is undefined: the renderer holds a raw pointer it cannot validate. An
///     unbound id is skipped like any unknown texture.
///   - A binding lives on the renderer it was made on. Call registerExternal only on the renderer
///     currently attached to `ctx`. A host that switches renderers (Context::setRenderer) calls
///     setExternalTexture(id, nullptr) on the old renderer itself; Context only tells the
///     renderer attached when the id is destroyed (or the next usable one).
///   - The renderer never releases an external texture, not even in ~Renderer, and never creates
///     one (gpuTexturesCreated() does not count it). Context::deviceLost() and resume() never
///     re-create or release externals; resume() unbinds ids destroyed while the renderer was
///     unusable.
///   - After a device re-creation (owning mode: recreateDevice(), or wb::App's
///     Lifecycle::DeviceReset), every external texture was created on the destroyed device:
///     drop those handles and never pass them to SDL_ReleaseGPUTexture (that device is gone; the
///     Destruction rule above no longer applies to them). The renderer has already forgotten the
///     bindings. For each id still in use, create a new texture on device() and call
///     setExternalTexture(id, newTexture); until then the id is skipped like an unbound id.
///     A borrowing host that replaces its device does the same with its new device.
///
/// Scenes and world screens (owning mode): setScene draws an app's own picture under a window's UI
/// (see Scene), and setWorldScreen keeps a WorldScreen's texture for it. Threads: setScene,
/// setWorldScreen, removeWorldScreen, hasScene and worldTexture belong to the thread that calls
/// render(), which SDL makes the thread that created the windows; nothing here is locked.
///
/// Pause (lifecycle): while paused (setPaused(true)), render() acquires, records and submits
/// nothing in either mode: owning mode returns before acquiring a command buffer, and calls no
/// Scene callback; borrowing mode
/// records nothing into the host's `cmd` and drops the targets. The queued texture uploads stay
/// queued for the first frame after setPaused(false), and nothing counts as a failure.
///
/// Errors (a failed GPU allocation, an unsupported target format) skip the affected work and set
/// SDL_GetError(); render() never throws on them (it passes on what a Scene's callbacks throw).
///
/// Device loss: SDL_GPU has no device-lost event or query (a lost Vulkan surface is re-created
/// by SDL_GPU itself and is not a device loss), so a loss is detected by counting:
///   - An owning renderer counts consecutive frames whose SDL_AcquireGPUCommandBuffer returned
///     null or whose SDL_SubmitGPUCommandBuffer failed (consecutiveFrameFailures()), and those
///     whose Scene::prepare threw while SDL_WaitForGPUIdle fails too. A
///     successful submit resets the count. A null swapchain texture (a hidden or minimized
///     window) and a paused render() are not failures. Borrowing mode counts nothing.
///   - wb::App re-creates the device after 3 failed frames (up to 5 attempts, 1 s apart; see
///     app.hpp): Context::deviceLost(), recreateDevice(), then Context::resume(), which
///     re-creates every texture, the font atlas included. Scenes and world screens stay
///     registered (Scene::deviceLost), and every world screen is drawn again. An attempt counts
///     until a frame is submitted on the new device (submittedFrames()), so a device that is
///     re-created but never submits also ends in the give-up error.
///   - Failed state: when recreateDevice() fails, the renderer has no device. device() returns
///     null, the counts return 0, hasTexture() and hasExternalTexture() return false, the texture
///     calls, render() and waitIdle() do nothing, and the destructor only frees memory. A later
///     recreateDevice() may still succeed. claimWindow() records the window, to be claimed by
///     the next successful recreateDevice().
///   - Borrowing hosts own the device, so they detect and handle a loss themselves:
///     ctx.deviceLost(), create a new device and Renderer::createBorrowing(newDevice),
///     ctx.setRenderer(newRenderer), ctx.resume(), then destroy the old renderer and device.
///     External textures are re-created and bound again by the host in either mode (see
///     "External textures" above).
class Renderer final : public RendererBackend {
public:
    /// Null (with SDL_SetError) if `device` is null, supports none of the embedded shader
    /// formats (SPIR-V, DXIL, MSL), or cannot render to and sample R16G16B16A16_FLOAT (the layer
    /// texture format, effects.md section 7).
    static std::unique_ptr<Renderer> createBorrowing(SDL_GPUDevice* device);

    /// Creates its own device (debug layers if options.debug, a specific backend if options.driver).
    /// Null (with SDL_SetError) if no device can be created, it supports no embedded shader format,
    /// or it cannot render to and sample R16G16B16A16_FLOAT (the layer texture format).
    static std::unique_ptr<Renderer> createOwning(const RendererOptions& options = {});

    /// Releases every GPU object the renderer created; never a borrowed device, targets or external
    /// textures. An owning renderer also waits for the GPU to go idle, releases the claimed windows
    /// and destroys its device.
    ~Renderer() override;
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    SDL_GPUDevice* device() const;
    bool owning() const { return owning_; }

    /// Owning mode: whether presenting waits for the display's refresh (default true). Off, each
    /// claimed window uses MAILBOX, else IMMEDIATE, else stays on VSYNC, as the device supports.
    /// It applies to the windows claimed now and later, and is kept by recreateDevice(). Returns
    /// whether every claimed window now presents as asked. False, with SDL_SetError, in borrowing
    /// mode, where the host owns the swapchain. UI thread only, between frames.
    bool setVsync(bool on);
    /// What is in use: true while vsync is asked for, and also while any claimed window had to stay
    /// on VSYNC because the device offers it nothing else.
    bool vsync() const;

    /// Owning mode: claims `window` for presentation under `id` (SDR, setVsync). False, with the SDL
    /// error kept, if claiming fails or in borrowing mode. In the failed state (see "Device
    /// loss") and from Scene::deviceLost it records the window and returns true. Claiming an id
    /// again replaces its window: the old window is released first, so if the new claim fails the
    /// id is left unclaimed. The id's scene stays.
    /// The window must stay alive until releaseWindow() or the renderer's destruction.
    bool claimWindow(WindowId id, SDL_Window* window);
    /// Releases the window claimed under `id` from the device; ignores unknown ids. Call before
    /// destroying the SDL window. The window's scene goes with it, also when it was not claimed.
    /// From a Scene's `record` the scene goes at once, but the window stays claimed until the frame
    /// is submitted: keep the SDL window until render() has returned.
    void releaseWindow(WindowId id);
    std::vector<WindowId> claimedWindows() const;

    /// The format of a scene image and of a world screen's texture.
    static constexpr SDL_GPUTextureFormat kSceneFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;

    /// Owning mode: draws `scene` under the UI of `window` from the next frame on, in place of the
    /// window's background and of an earlier scene; one with an empty `record` removes it. It
    /// waits for a window that is not claimed yet, and stays until it is removed or its window
    /// released. It asks for no frame: Context::requestRedraw does, for the first one and for
    /// every moving one. Call it between frames or from a Scene's callback, never between
    /// Context::prepareFrame and render. In borrowing mode it fails with SDL_SetError.
    void setScene(WindowId window, Scene scene);
    /// Whether the window has a scene. The Context then paints no background in it.
    bool hasScene(WindowId window) const override;
    /// Owning mode: keeps a texture of the screen (of its pixelSize(), following it) and draws it
    /// whenever its content changed or WorldScreen::invalidateRender asked, before any scene,
    /// also when none uses it, and again in the next frame after an effect of it failed. The
    /// renderer remembers the window's id only, until removeWorldScreen, or until a frame comes
    /// without that window (it was destroyed). A screen may be made and set while a frame is
    /// painted: that frame does not count, and the next one draws it. The screen's window must
    /// exist. The screen may be destroyed at any time. Setting it again changes nothing. In
    /// borrowing mode it fails with SDL_SetError.
    void setWorldScreen(WorldScreen& screen);
    /// Forgets a world screen, by its window's id, and releases its texture (at the end of the
    /// frame when a Scene's callback asks). Unknown ids are ignored; borrowing mode fails with
    /// SDL_SetError.
    void removeWorldScreen(WindowId window);
    /// A world screen's texture, to sample in a Scene's `record`: kSceneFormat, premultiplied and
    /// sRGB-encoded. Null until the screen has been drawn at its size (from the `record` of its
    /// first frame on), and for an unknown id. Ask in every `record`: a resized screen gets
    /// another texture, and so does a re-created device. The renderer releases it.
    SDL_GPUTexture* worldTexture(WindowId window) const;

    /// Borrowing mode: the command buffer and the targets for the next render().
    void beginFrame(SDL_GPUCommandBuffer* cmd);
    void setTarget(WindowId window, const RenderTarget& target);

    std::size_t textureCount() const;
    bool hasTexture(TextureId id) const;
    /// How many GPU textures createTexture() has created (successful SDL_CreateGPUTexture calls),
    /// for tests and diagnostics.
    std::uint64_t gpuTexturesCreated() const;

    /// External textures (see above). registerExternal registers `texture` with
    /// ctx.createExternalTexture({width, height, RGBA8}) and binds it under the new id; it returns
    /// TextureId::Invalid (with SDL_SetError) for a null texture or a non-positive size.
    TextureId registerExternal(Context& ctx, SDL_GPUTexture* texture, int width, int height);
    /// Binds `texture` under `id`, replacing and releasing a texture the renderer created under
    /// `id` (and dropping its queued uploads); null unbinds. Ignores TextureId::Invalid and
    /// TextureId{1} (with SDL_SetError). destroyTexture(id) and createTexture(id, ...) unbind it.
    void setExternalTexture(TextureId id, SDL_GPUTexture* texture);
    /// Whether a host texture is bound under `id`. textureCount() and hasTexture() count only
    /// the textures the renderer created. After ctx.destroyTexture(id) while the Context is
    /// suspended or device-lost, it stays true until the next resume(); releasing the SDL texture
    /// in that window is still safe, because a suspended Context renders nothing.
    bool hasExternalTexture(TextureId id) const;

    /// Pauses or unpauses render() (see "Pause" above). Safe from any thread (an atomic), so an
    /// SDL event watch may pause the renderer wherever DID_ENTER_BACKGROUND is raised.
    void setPaused(bool paused);
    bool paused() const;
    /// SDL_WaitForGPUIdle(device()): returns once the GPU has finished all submitted work.
    /// UI thread (the thread that owns the device) only.
    void waitIdle();

    /// Device loss (see above). Owning mode only.
    /// Consecutive failed frames; 0 after a successful submit and after recreateDevice().
    std::uint32_t consecutiveFrameFailures() const;
    /// Frames submitted successfully on the current device; 0 after recreateDevice().
    std::uint64_t submittedFrames() const;
    /// Re-creates the device from the options given to createOwning(): waits for the GPU to go
    /// idle (a failure is ignored), releases every GPU object and claimed window, destroys the
    /// device, then creates a new device and re-claims every window. The renderer then holds no
    /// texture and no external binding, and the failure count is 0; Context::resume() (after
    /// Context::deviceLost()) re-creates the textures. False, with SDL_SetError, in borrowing
    /// mode (nothing changes) or when the new device, its pipelines or a window claim fail (the
    /// failed state): one window that cannot be claimed fails the whole re-creation, even if every
    /// other window could be. UI thread only; the Renderer object stays the same.
    bool recreateDevice();

    /// Custom shaders (custom_effect.glsl). registerShader registers `desc` under a new id
    /// from wb::detail::nextShaderId() and builds its pipelines at once: one for the offscreen
    /// layer format and one per target format the renderer has seen (setTarget, claimWindow);
    /// a format first seen later gets its pipeline with its built-in ones. Returns the id, or
    /// ShaderId::Invalid with the reason in *error (when given; also SDL_SetError) when the
    /// device's format has no bytes, the SPIR-V is not a fragment shader with an entry point
    /// "main", or SDL cannot create the shader or a pipeline. registerShaderAs registers under
    /// `id` (one another renderer returned, so both draw the same Effects::shader); Invalid, or an
    /// id already registered here, fails. An owning renderer keeps the bytes and registers its
    /// shaders again on recreateDevice (one that then fails is dropped). releaseShader forgets the
    /// id at once (later frames composite its layers plainly, as an unknown id does); SDL releases
    /// the GPU objects once the command buffers using them complete. Unknown ids are ignored.
    /// UI thread, outside render().
    ShaderId registerShader(const CustomShaderDesc& desc, std::string* error = nullptr);
    ShaderId registerShaderAs(ShaderId id, const CustomShaderDesc& desc, std::string* error = nullptr);
    void releaseShader(ShaderId id);

    /// Effects: counters since the device was created (recreateDevice starts them again from
    /// zero; the failed state reports zeros). Pipelines are created with the renderer (the
    /// R16G16B16A16_FLOAT layer format) and for each target format at setTarget(), claimWindow() and
    /// device re-creation, and for each custom shader at registerShader; render() creates them
    /// only for a format first seen there (a host that never calls setTarget for it).
    struct Stats {
        std::uint64_t pipelinesCreated = 0;
        std::uint64_t samplersCreated = 0;   ///< linear and nearest, with the renderer
        std::uint64_t layerPasses = 0;       ///< offscreen layer content passes
        std::uint64_t layerCacheHits = 0;    ///< layer composites drawn from a cached texture, no pass
        std::uint64_t blurPasses = 0;        ///< blur and dilate passes (spreads and backdrops)
        std::uint64_t backdropCaptures = 0;  ///< backdrop capture passes
        std::uint64_t layerTexturesCreated = 0;  ///< offscreen textures created for the pool
        std::uint64_t layerTexturesLive = 0;     ///< offscreen textures alive now
        std::uint64_t customShadersLive = 0;     ///< custom shaders registered now
    };
    Stats stats() const;

    void createTexture(TextureId id, const TextureDesc& desc, std::span<const std::byte> pixels) override;
    void updateTexture(TextureId id, int x, int y, int w, int h, std::span<const std::byte> pixels) override;
    void destroyTexture(TextureId id) override;
    /// Creates the offscreen textures the frames' layers and backdrops need (pooled), so render()
    /// creates none while the host's command buffer is open. Called by Context::prepareFrame().
    void prepareFrame(std::span<const FrameOutput> frames) override;
    /// Releases every offscreen layer and pool texture (the layer cache with them), whatever its
    /// age, and returns their bytes; the next frame renders its layers again. Context::trimMemory
    /// calls it on the host thread between frames; 0 between beginFrame and render, and with no
    /// device.
    std::size_t trimMemory() override;
    void render(std::span<const FrameOutput> frames) override;

private:
    /// @cond WB_INTERNAL
    friend struct detail::RendererAccess;
    /// @endcond
    /// RendererOptions with an owned driver name: re-creation never reads the caller's pointer.
    struct StoredOptions {
        bool debug;
        std::string driver;
    };
    /// A registered custom shader's bytes, for recreateDevice (owning mode).
    struct StoredShader {
        std::vector<std::byte> spirv, msl, dxil;
        std::string mslEntry;
    };

    Renderer(std::unique_ptr<detail::GpuCore> core, bool owning);

    void unclaimWindow(WindowId id);  ///< releaseWindow, but the scene stays
    /// The image a window is drawn into in this frame; nullopt without one.
    std::optional<RenderTarget> acquireTarget(SDL_GPUCommandBuffer* cmd, WindowId id);

    void renderOwning(std::span<const FrameOutput> frames);
    const RenderTarget* targetFor(WindowId id) const;
    void releaseDevice();
    bool createDevice();
    void forgetImages();
    void reclaimMovedSurfaces();  ///< where surfaceOf_ is set (renderOwning)
    /// The window's native surface now; null for none, and where surfaceOf_ is not set.
    void* surfaceNow(SDL_Window* window) const { return surfaceOf_ ? surfaceOf_(window) : nullptr; }
    /// Sets a claimed window's swapchain parameters: the only place that does.
    bool applySwapchain(SDL_GPUDevice* device, WindowId id, SDL_Window* window);

    std::unique_ptr<detail::GpuCore> core_;  ///< null only in the failed state (owning mode)
    bool owning_ = false;
    StoredOptions options_{};
    std::uint32_t frameFailures_ = 0;
    std::uint64_t submittedFrames_ = 0;
    std::uint32_t injectedFrameFailures_ = 0;
    bool injectedRecreateFailure_ = false;
    enum class Reclaim : std::uint8_t { Real, Fails, NotKept };
    Reclaim reclaim_ = Reclaim::Real;  ///< RendererAccess::injectReclaim
    SDL_GPUCommandBuffer* cmd_ = nullptr;
    bool warnedLateTexture_ = false;  ///< the frame-order message is logged once
    int extentLimit_ = kMaxLayerExtent;  ///< RendererAccess::injectLayerExtentLimit, kept across re-creation
    /// This frame's targets (borrowing: setTarget; owning: the acquired swapchain textures),
    /// cleared after each render() and kept at capacity, so a frame allocates nothing.
    std::vector<std::pair<WindowId, RenderTarget>> targets_;
    std::vector<WindowId> releases_;           ///< releaseWindow calls of this frame's `record`s
    std::map<WindowId, SDL_Window*> windows_;  ///< owning mode
    bool vsync_ = true;                        ///< what setVsync asked for
    /// How each window claimed on the current device presents.
    std::map<WindowId, SDL_GPUPresentMode> presentModes_;
    /// The ANativeWindow of a window, null between surfaceDestroyed and surfaceCreated. Set on Android
    /// only (and by RendererAccess::followSurfaces): elsewhere a window keeps its native window.
    std::function<void*(SDL_Window*)> surfaceOf_;
    enum class Image : std::uint8_t { None, Got, Missing, Refused };
    struct WindowNote {
        /// The ANativeWindow that the swapchain was made for (Android; null elsewhere, and while SDL does
        /// not have the window). A window with another one (a re-created activity) is claimed again.
        void* surface = nullptr;
        void* failedSurface = nullptr;  ///< the one whose claim last failed: that is logged once
        Image image = Image::None;      ///< what it got in the last render() (RendererAccess::image)
    };
    std::map<WindowId, WindowNote> notes_;  ///< owning mode: about the windows in windows_
    std::map<ShaderId, StoredShader> shaders_;  ///< registered custom shaders (owning mode)
    std::unique_ptr<detail::SceneHost> scenes_;  ///< scenes and world screens; null in borrowing mode
    /// RendererAccess::standIn: windows drawn into a texture instead of a swapchain image.
    std::map<WindowId, RenderTarget> standIns_;
    std::atomic<bool> paused_{false};
    bool reachedWindow_ = false;  ///< RendererAccess::reachedWindow
    std::string refusal_;         ///< why SDL last refused a window its image
};

// Lifecycle on phones:
//   - SDL delivers the lifecycle events (DID_ENTER_BACKGROUND, WILL_ENTER_FOREGROUND and the
//     others) only to event watches: SDL_SendAppEvent runs the watches on the thread that raised
//     the event and never queues it, so SDL_PollEvent never returns one on a device.
//   - iOS rule: once DID_ENTER_BACKGROUND's watch returns, the app must submit no more GPU work
//     (iOS kills an app that does).
//   - wb::App handles this itself (see app.hpp): in its watch, on the UI thread, it suspends the
//     Context, pauses its renderer and waits for the GPU to go idle before the watch returns.
//   - An embedded host adds its own watch (SDL_AddEventWatch) and, for DID_ENTER_BACKGROUND on
//     the thread that owns the Context and the device, calls ctx.suspend() and then
//     SDL_WaitForGPUIdle(device) (or Renderer::waitIdle()) before returning; it also stops
//     acquiring command buffers itself. On WILL_ENTER_FOREGROUND it calls ctx.resume(). From
//     any other thread a watch must not call the Context: record the event and wake the UI
//     thread instead (Platform's own watch does that; see Platform::manageLifecycle()).
//   - A watch runs holding SDL's watch lock: it must not wait for a thread that calls
//     Context::post() or pushes SDL events (that thread waits for the watch lock: a deadlock).

/// SDL3 platform: windows, clipboard, cursors, text input, DPI sync and the coalesced wake event.
/// Requires SDL_INIT_VIDEO to be initialised and outlive the Platform. It has no Context member:
/// methods take the Context they act on. UI thread only, except wakeHook()'s callable.
///
/// Units: platform logical units = SDL window coordinates x pixelDensity / displayScale
/// (toLogicalFactor). Each mapped window caches that factor; syncWindows refreshes it.
///
/// Wake event: never consume or flush it except through processEvent(), or the pending flag stays
/// set and no further wake is pushed. SDL event watches and filters may run on any thread that
/// pushes an event. Call Context from one only on the UI thread and never re-entrantly (see
/// wb::App's live-resize watch).
/// ~Platform must run before SDL_Quit (it destroys windows and cursors).
///
/// Handlers: the window-destroying handler (setWindowDestroyingHandler) fires BEFORE
/// SDL_DestroyWindow whenever a mapped window (owned or attached) is forgotten: detachWindow,
/// destroyWindow, syncWindows, a replaced mapping, a createWindow rollback and ~Platform. So an owning renderer can releaseWindow() while the SDL
/// window is still alive. Exception: a host window destroyed without detachWindow is dropped on
/// SDL_EVENT_WINDOW_DESTROYED without the window-destroying handler (see attachWindow). The
/// Platform calls its handlers for as long as it lives: clear the window-created and
/// window-destroying handlers (set them to nullptr) before destroying anything they capture.
///
/// Teardown with an owning Renderer wired to these handlers (destroy the Context first; it
/// calls neither backend), either:
///   - clear the handlers, destroy the Renderer (it releases the windows it still claims, which
///     are alive), then the Platform (this is what wb::App does); or
///   - destroy the Platform first, handlers still set: ~Platform releases each window through
///     the window-destroying handler while the Renderer is alive, then destroys it. Destroy the
///     Renderer after.
/// Never destroy the Renderer while a handler that captures it is still set: ~Platform would
/// call into it. Never destroy the Platform before the Renderer with the handlers cleared: the
/// Renderer would still claim destroyed windows.
class Platform final : public PlatformBackend {
public:
    /// Registers the wake event type with SDL_RegisterEvents(1).
    Platform();
    /// Fires the window-destroying handler for each mapped window, destroys the owned ones, closes open
    /// gamepads and frees cached cursors. Host windows from attachWindow are never destroyed.
    ~Platform() override;
    Platform(const Platform&) = delete;
    Platform& operator=(const Platform&) = delete;

    /// Creates an owned SDL window (HIDDEN | RESIZABLE | HIGH_PIXEL_DENSITY) for `w`, titled
    /// w.title(), sized w.size() converted with the primary display's content scale, with w's
    /// size limits (not RESIZABLE when w.resizable() is false, except on phones). Null (with
    /// the SDL error kept) on failure. Does not fire the window-created handler.
    SDL_Window* openWindow(Window& w);
    /// Maps a host-owned window to `w`. It is never destroyed. Replaces an existing mapping. The
    /// host window's state is reported at once (Window::applyState), then through processEvent.
    /// Call detachWindow before SDL_DestroyWindow(host): that fires the window-destroying handler
    /// while the window is alive, so a renderer can release it. A host window destroyed without detaching
    /// is dropped from the mapping when processEvent sees its SDL_EVENT_WINDOW_DESTROYED, without
    /// the window-destroying handler (the handle is already gone).
    void attachWindow(Window& w, SDL_Window* host);
    /// Forgets the mapping (firing the window-destroying handler first) and destroys the window if
    /// owned.
    void detachWindow(WindowId id);
    SDL_Window* sdlWindow(WindowId id) const;
    std::optional<WindowId> windowId(SDL_WindowID id) const;

    /// For every mapping whose context window exists: setDpiScale(display scale) and
    /// resize(pixel size / the dpi the window then has) when the values changed, and refresh the
    /// cached factor. Mappings whose context window is gone are dropped as detachWindow does.
    /// Then applies the safe area (SDL_GetWindowSafeArea, through safeInsetsFromRect with the
    /// refreshed factor) with Window::setSafeInsets. When an SDL query fails (the display scale,
    /// the pixel size, the window size or the safe area), that value is left as it was: the
    /// window keeps its previous dpi scale, size or safe insets (possibly stale) until a later
    /// sync succeeds.
    /// Returns whether any window's dpi scale, size or safe insets changed.
    bool syncWindows(Context& ctx);
    /// Replaces SDL's display scale (SDL_GetWindowDisplayScale) for every mapped window and every
    /// window opened or attached afterwards: the dpi scale, the logical size, the cached factor
    /// (pointer mapping, the text input area, the safe insets, the size limits) and windowScale
    /// follow it. nullopt, or a value that is not finite or not above 0, gives SDL's back. When
    /// the value changed it re-syncs (syncWindows) and returns whether any window changed.
    /// Android: SDL 3.4.22 reads the display's density only at startup, so a display-size change
    /// would keep the old scale. sdl3::NativeLink (and so wb::App) drives this override from the
    /// native module's density there: it sets it at the first density report and at each change,
    /// so a value set here lasts until the next report. Elsewhere nothing reports a density and
    /// the override is the host's alone.
    bool setDisplayScaleOverride(Context& ctx, std::optional<float> scale);

    /// Starts (options set) or stops (nullopt) SDL text input, the on-screen keyboard on phones,
    /// on the window mapped to `id`; ignores unknown ids. Context calls it when focus moves to or
    /// from a widget whose acceptsTextInput() is true, when the focused widget's
    /// textInputOptions() change, and again on a tap on the focused one:
    /// SDL_StartTextInputWithProperties shows a hidden keyboard again, also when SDL stopped text
    /// input itself (Android stops it when the user closes the keyboard with Back). The options
    /// map to SDL's text input properties: TextInputKind::Text, Number, Password, Email and Name
    /// to SDL_TEXTINPUT_TYPE_TEXT, SDL_TEXTINPUT_TYPE_NUMBER (on Android with a decimal point),
    /// SDL_TEXTINPUT_TYPE_TEXT_PASSWORD_HIDDEN, SDL_TEXTINPUT_TYPE_TEXT_EMAIL and
    /// SDL_TEXTINPUT_TYPE_TEXT_NAME; Url, Phone and Search to SDL_TEXTINPUT_TYPE_TEXT, with
    /// Android's input type set (SDL_PROP_TEXTINPUT_ANDROID_INPUTTYPE_NUMBER: a URI text field, a
    /// phone keypad, plain text, carrying the capitalisation and autocorrect flags); autocorrect
    /// to SDL_PROP_TEXTINPUT_AUTOCORRECT_BOOLEAN and the capitalisation, unless Default (Url's
    /// Default is none), to SDL_PROP_TEXTINPUT_CAPITALIZATION_NUMBER (ignored for Password and
    /// Number). The return key hint is ignored: SDL3 has no way to set the Return key's label.
    /// Options that differ from the ones text input is running with stop it first and start it
    /// again with the new ones, so the on-screen keyboard is re-created with the new kind (SDL on
    /// Android reads the hints only when it shows the keyboard); the same options again only
    /// start it (showing a hidden keyboard). How far a platform honours the hints is SDL's
    /// (desktop keyboards ignore the kind).
    void setTextInput(WindowId id, const std::optional<TextInputOptions>& options) override;
    /// Calls SDL_SetTextInputArea on the window mapped to `id` (ignores unknown ids), with the
    /// logical rect and cursor offset converted by the window's cached factor (the inverse of
    /// toLogical): x and y floored, w and h ceiled, the cursor rounded.
    ///
    /// IME composition: SDL_EVENT_TEXT_EDITING becomes TextEditingEvent, which TextField draws
    /// inline. wb::App sets SDL_HINT_IME_IMPLEMENTED_UI to "composition" before SDL_Init, so the
    /// OS draws only the candidate list. That SDL_SetHint replaces a value the host set earlier
    /// with SDL_SetHint; the SDL_IME_IMPLEMENTED_UI environment variable still wins. An embedded
    /// host that wants inline composition sets SDL_HINT_IME_IMPLEMENTED_UI=composition itself
    /// before SDL_Init; without it the OS draws the composition and the committed text still
    /// arrives as TextInputEvent. How far the hint applies depends on the platform: Windows
    /// honours it fully; on X11 and Wayland it depends on the IME framework (IBus, Fcitx, the
    /// compositor's text-input protocol); on Android and iOS the soft keyboard decides whether
    /// and how composition is reported.
    void setTextInputArea(WindowId id, const TextInputArea& area) override;
    /// SDL_ClearComposition on the window mapped to `id`; ignores unknown ids.
    void clearComposition(WindowId id) override;
    /// The key the current layout prints at position (SDL_GetKeyFromScancode); position itself when
    /// the layout prints something there that has no Key.
    Key keyAt(Key position) override;
    /// The character that key events report at position under the current layout, in upper case.
    /// SDL's options apply (SDL_HINT_KEYCODE_OPTIONS), as for keyAt: by default the digit row of a
    /// French keyboard shows its digits, and a Cyrillic keyboard Latin letters.
    std::string keyLabel(Key position) override;

    /// A thread-safe callable that pushes one wake event unless one is already pending. It runs
    /// on the posting thread with no Context lock held, so it calls no Context method other than
    /// post() (and it calls none). It shares state with this Platform and stays safe to call
    /// after the Platform is gone (it then pushes an event nobody reads, which SDL discards).
    std::function<void()> wakeHook();
    Uint32 wakeEventType() const;

    /// Handles one SDL event. Returns true if it was consumed. The wake event clears the pending
    /// flag so the next post pushes a new one. Window and display events re-sync (syncWindows: pixel
    /// size, display scale, resized, safe area, display orientation, display content scale),
    /// request a redraw (exposed) or call the close-request handler; gamepad added/removed
    /// open/close the gamepad (a failed open is ignored); everything translateEvent maps is queued with
    /// ctx.queueEvent. SDL_EVENT_WINDOW_DESTROYED drops a still-mapped window (see attachWindow).
    /// SDL_EVENT_SYSTEM_THEME_CHANGED sets the Context's system appearance (appearanceFromSdl).
    /// SDL_EVENT_WINDOW_MAXIMIZED, MINIMIZED, RESTORED, ENTER_FULLSCREEN and LEAVE_FULLSCREEN (and
    /// SHOWN, which ends a minimise) report the window's state (Window::applyState).
    /// SDL_EVENT_WINDOW_SHOWN and SDL_EVENT_WINDOW_FOCUS_GAINED make the window the most recently
    /// raised (see windowAt) and are otherwise handled as before.
    /// SDL_EVENT_WINDOW_FOCUS_LOST calls Context::keyboardFocusLost, so a modifier that SDL lets go
    /// with the focus (Alt+Tab) is no captured input. SDL_EVENT_WINDOW_FOCUS_GAINED calls
    /// Context::keyboardFocusGained, so neither is one that was already held when the focus came.
    /// SDL_EVENT_WINDOW_FOCUS_LOST during a sticky drag (Context::dragSticky, drag_drop.hpp) posts
    /// a job (Context::post) that cancels the drag if it is still sticky and the keyboard focus is
    /// in no window of this Platform: the app lost focus (the user switched to another app).
    /// Posted, not done here, so a dropping click already queued is routed first; focus moving
    /// to another window of this Platform does not cancel. Embedded hosts that do not call
    /// processEvent call Context::cancelDrag on focus loss while dragSticky() is true.
    /// Lifecycle (while manageLifecycle() is true): DID_ENTER_BACKGROUND suspends and
    /// WILL_ENTER_FOREGROUND resumes the context. An SDL event watch also records those two
    /// events (it must not touch the Context) and pushes the wake event, and the next
    /// processEvent call, for any event, applies the recorded state first. While
    /// manageLifecycle() is false both ignore the lifecycle events (processEvent returns false).
    bool processEvent(Context& ctx, const SDL_Event& e);
    /// For an input event that the host keeps for itself instead of giving it to processEvent (a
    /// key, press or stick the game takes): the UI does not get it, but the input family still
    /// follows it (Context::queueKeptInput). wb::App calls it for what its event filter keeps. Any
    /// event that translateEvent does not map does nothing. Give every release to processEvent.
    void noteKeptInput(Context& ctx, const SDL_Event& e);

    /// Whether the Platform applies DID_ENTER_BACKGROUND and WILL_ENTER_FOREGROUND (see
    /// processEvent). Default true, for embedded hosts; wb::App sets it to false because it
    /// handles the lifecycle in its own watch. Safe to call from any thread: the watch reads it on
    /// whatever thread pushes an event, so it may be set at any time; an event already in the
    /// watch may still see the old value, so set it right after construction for a guarantee. On
    /// iOS the deferred apply comes too late for DID_ENTER_BACKGROUND (see "Lifecycle on phones"
    /// above).
    ///@{
    void setManageLifecycle(bool on);
    bool manageLifecycle() const;
    ///@}

    /// The one handler called after createWindow created and mapped an owned SDL window (not for
    /// openWindow or attachWindow), replacing any earlier one; null removes it. It may throw (a
    /// renderer that cannot claim the window, say): createWindow then destroys the new SDL window
    /// and rethrows, so Context rolls the window back.
    void setWindowCreatedHandler(std::function<void(WindowId, SDL_Window*)> handler);
    /// The one handler called before SDL_DestroyWindow whenever a mapped window is forgotten (see
    /// "Handlers" above), replacing any earlier one; null removes it.
    void setWindowDestroyingHandler(std::function<void(WindowId, SDL_Window*)> handler);
    /// The one handler processEvent calls for SDL_EVENT_WINDOW_CLOSE_REQUESTED on a mapped window
    /// (never ~Platform), replacing any earlier one; null removes it.
    void setCloseRequestHandler(std::function<void(WindowId)> handler);

    /// When true, createWindow creates its windows hidden and showPendingWindows() shows them, so
    /// a host can show a window only after its first frame was rendered at the right scale
    /// (wb::App sets it). Default false: createWindow windows are shown at once.
    ///@{
    void setCreateHidden(bool on) { createHidden_ = on; }
    bool createHidden() const { return createHidden_; }
    ///@}
    /// Whether `id` was created hidden by createWindow and not shown yet.
    bool isPendingShow(WindowId id) const;
    /// Shows every window still pending; returns whether there was any.
    bool showPendingWindows();

    bool supportsMultipleWindows() const override;
    /// What this platform offers (backend.hpp). On the desktop (not Android or iOS): raiseWindows,
    /// and, unless the video driver is Wayland, windowPositions (from the same check as
    /// windowOrigin), moveWindows, previewWindows, globalPointer, pointerCapture and displays.
    /// moveWindows is reported on every non-Wayland desktop driver, offscreen included, whose
    /// shown windows ignore moves. windowStates and windowLimits on every desktop driver; on phones
    /// windowStates only (for fullscreen).
    PlatformCapabilities capabilities() const override;
    /// Constants per build platform, not OS queries (longPressSeconds, doubleTapSeconds,
    /// touchSlop, doubleTapSlop, overscroll): Android 0.4, 0.3, 8, 100, Stretch; iOS 0.5, 0.35,
    /// 10, 32, Bounce; the desktop 0.5, 0.5, 8, 16, Bounce. haptics is true everywhere;
    /// selectionHandles is Lollipop on iOS, Teardrop on Android and the desktop.
    std::optional<GestureSettings> gestureDefaults() const override;
    std::optional<TextScaleSettings> textScaleDefaults() const override;
    /// Creates an owned window (shown, or hidden when createHidden() is set) with
    /// SDL_CreateWindowWithProperties and fires the window-created handler. The size is desc.size converted
    /// with the real display scale; desc.dpiScale is ignored (syncWindows applies the display's).
    /// desc.limits apply from the start (the size is kept within them).
    /// desc.desktopPos, when set, is the window's position in SDL's global window coordinates
    /// (as windowOrigin), rounded; Wayland ignores it. A WindowKind::Preview window is borderless,
    /// always on top, a utility window, not focusable and not resizable, and is shown at once
    /// without activation: never pending under createHidden(). Throws std::runtime_error with
    /// SDL_GetError() if SDL cannot create the window, so Context rolls back or floats the window.
    void createWindow(WindowId id, const WindowDesc& desc) override;
    void destroyWindow(WindowId id) override;
    void setWindowRect(WindowId id, Rect screenLogical) override;
    void setWindowTitle(WindowId id, std::string_view title) override;
    void setClipboardText(std::string_view text) override;
    std::string clipboardText() override;
    bool hasClipboardText() override;  ///< SDL_HasClipboardText
    void setCursor(Cursor c) override;
    /// Window positions for drags between windows (backend.hpp), in SDL's global window
    /// coordinates: windowOrigin is SDL_GetWindowPosition as it is; windowScale is SDL
    /// coordinates per platform logical unit (1 / the window's cached factor), so windows on
    /// displays of different scales map through one space; windowAt is the mapped window,
    /// neither hidden nor minimized nor a Preview window, whose SDL position and size hold the
    /// point, the most recently raised where several do. SDL cannot read the stacking order, so
    /// the Platform keeps a raise sequence per window, bumped when the window is mapped
    /// (createWindow, openWindow, attachWindow), by raiseWindow, and by processEvent for its
    /// SDL_EVENT_WINDOW_SHOWN and SDL_EVENT_WINDOW_FOCUS_GAINED. That matches what the user sees
    /// whenever WidgetBox or the user raised the window last; a window another app raised
    /// without a focus change is not seen. A hidden or minimized window has no origin either. On
    /// Wayland (SDL_GetCurrentVideoDriver() is "wayland") windowOrigin and windowAt return
    /// nullopt: clients get no global positions, so drags stay in their window. Unknown ids return
    /// nullopt (windowScale: 1).
    std::optional<Vec2> windowOrigin(WindowId id) override;
    float windowScale(WindowId id) override;
    std::optional<WindowId> windowAt(Vec2 desktop) override;
    /// The optional calls (backend.hpp). Each answers as unsupported (false, nothing done, nullopt
    /// or empty) for an unknown id, without its capability, or when SDL fails.
    /// moveWindow: SDL_SetWindowPosition at the rounded desktop point (SDL's global window
    /// coordinates); returns SDL's answer. The offscreen driver has no move of its own: SDL
    /// answers false there, though a hidden window takes the position (a shown one keeps its).
    bool moveWindow(WindowId id, Vec2 desktopTopLeft) override;
    /// SDL_RaiseWindow, and the window becomes the most recently raised for windowAt. A Preview
    /// window is left alone: it is always on top already and must not be activated.
    void raiseWindow(WindowId id) override;
    /// SDL_GetGlobalMouseState, in SDL's global window coordinates.
    std::optional<Vec2> globalPointerPos() override;
    /// SDL_CaptureMouse(on). Capturing needs the window to have mouse focus (SDL_GetMouseFocus):
    /// otherwise false and nothing is done. Releasing (off) always asks SDL. Returns SDL's result.
    bool setPointerCapture(WindowId id, bool on) override;
    /// SDL_GetDisplays, each with SDL_GetDisplayUsableBounds; a display whose bounds SDL cannot
    /// read is left out.
    std::vector<Rect> displays() override;
    /// SDL_RumbleGamepad on the pad this Platform opened for the id (the SDL joystick id), the
    /// strengths scaled to 0..0xFFFF; false for a pad it did not open or when SDL fails.
    bool rumbleGamepad(int id, float low, float high, std::uint32_t ms) override;
    /// SDL_SetGamepadPlayerIndex on the pad this Platform opened for the id (-1 clears it).
    void setGamepadPlayer(int id, int player) override;
    /// SDL_MaximizeWindow, SDL_MinimizeWindow and SDL_RestoreWindow (Fullscreen: as
    /// setWindowFullscreen(id, true)), for owned and attached windows. SDL keeps a hidden window's
    /// request until it is shown. False, doing nothing, for an unknown id, a Preview window, any
    /// state but Fullscreen on phones, and when SDL refuses (a window that is not resizable cannot
    /// be maximised). processEvent reports the outcome (Window::applyState).
    bool setWindowState(WindowId id, WindowState s) override;
    /// SDL_SetWindowFullscreen at the desktop's size, likewise. On Android it hides the system
    /// bars, on iOS the status bar.
    bool setWindowFullscreen(WindowId id, bool on) override;
    /// SDL_SetWindowMinimumSize, SDL_SetWindowMaximumSize and SDL_SetWindowResizable, for owned and
    /// attached windows, converted with the window's cached factor (a minimum rounded up, a
    /// maximum down) and again by syncWindows when that factor changes. SDL resizes a window whose
    /// size breaks them. Only what was ever set is applied, so an attached window keeps the host's
    /// own limits until then. Nothing for unknown ids, Preview windows and on phones.
    void setWindowLimits(WindowId id, const WindowLimits& limits) override;
    /// SDL_SetWindowSize, likewise; syncWindows then reports the size SDL gave the window.
    bool setWindowSize(WindowId id, Size logical) override;

private:
    /// @cond WB_INTERNAL
    friend struct detail::PlatformAccess;  // src/sdl3/platform_access.hpp
    /// @endcond
    struct Entry {
        SDL_Window* window = nullptr;
        SDL_WindowID sdlId = 0;  ///< kept: SDL_GetWindowID fails once the handle is destroyed
        bool owned = false;
        float factor = 1.0f;
        bool pendingShow = false;
        WindowKind kind = WindowKind::Normal;
        std::uint64_t raiseSeq = 0;  ///< see windowAt: higher means raised more recently
        /// The options text input was last started with (setTextInput); nullopt once stopped.
        std::optional<TextInputOptions> textInput;
        /// SDL's minimised, fullscreen and maximised flags as its window events reported them.
        SDL_WindowFlags stateFlags = 0;
        /// The limits last asked for, whether a minimum or a maximum ever was, and the factor they
        /// were last converted with.
        WindowLimits limits{};
        bool minSet = false, maxSet = false;
        float limitsFactor = 0.0f;
    };
    static constexpr int kBackground = 1, kForeground = 2;
    struct WakeState {
        std::atomic<bool> pending{false};
        std::atomic<Uint32> type{0};
        /// Pushes one wake event unless one is pending (wakeHook()'s callable).
        void push();
    };

    static bool SDLCALL lifecycleWatch(void* userdata, SDL_Event* e);
    static void applyLifecycle(Context& ctx, int state);
    std::optional<WindowInfo> lookupWindow(Context& ctx, SDL_WindowID id) const;
    /// The display scale of `w`: setDisplayScaleOverride's value, else SDL's.
    float displayScaleOf(SDL_Window* w) const;
    /// toLogicalFactor of `w`'s pixel density and displayScaleOf(w).
    float factorOf(SDL_Window* w) const;

    SDL_Window* makeWindow(const WindowDesc& desc, bool shown, float& factor);
    void map(WindowId id, const Entry& e);
    /// Gives SDL the entry's limits, converted with its factor.
    void convertLimits(Entry& e);
    void raise(Entry& e) { e.raiseSeq = ++raiseCounter_; }
    void forget(std::map<WindowId, Entry>::iterator it, bool swallow = false);

    std::map<WindowId, Entry> windows_;
    std::map<SDL_WindowID, WindowId> bySdlId_;
    std::uint64_t raiseCounter_ = 0;
    std::map<Cursor, SDL_Cursor*> cursors_;
    std::map<SDL_JoystickID, SDL_Gamepad*> gamepads_;
    std::shared_ptr<WakeState> wake_;
    /// Lives as long as the Platform: a posted job checks it before using the Platform.
    std::shared_ptr<char> alive_ = std::make_shared<char>();
    /// Whether SDL's keyboard focus is a window this Platform maps.
    bool ownsKeyboardFocus() const;
    /// Latest lifecycle state seen by the event watch: 0 none, kBackground or kForeground.
    std::atomic<int> lifecycle_{0};
    /// Read by the event watch on whatever thread pushes an event.
    std::atomic<bool> manageLifecycle_{true};
    std::function<void(WindowId, SDL_Window*)> windowCreated_, windowDestroying_;
    std::function<void(WindowId)> closeRequested_;
    bool createHidden_ = false;
    SDL_WindowFlags windowFlags_ = 0;  ///< PlatformAccess::setWindowFlags
    std::optional<float> displayScale_;  ///< setDisplayScaleOverride's value
};

/// The desktop file system through SDL3: SDL_EnumerateDirectory with SDL_GetPathInfo per entry
/// (kind, size, modification time in Unix seconds, floored, so times before 1970 floor too; an
/// entry SDL_GetPathInfo cannot read, such as a broken symbolic link, is listed as
/// FileKind::Other), SDL_CreateDirectory, and paths in nativePathStyle(). A name starting with '.'
/// is hidden. It lists synchronously: listDirectory calls `done` before it returns, on the
/// calling (UI) thread; a host that wants a background worker wraps it. A folder that cannot be
/// listed answers SDL_GetError()'s message.
///   - places(): Home, Desktop, Documents and Downloads from SDL_GetUserFolder (each skipped when
///     SDL answers null), then the roots: "/" on POSIX; on Windows each drive letter C to Z whose
///     "X:\\" SDL_GetPathInfo answers (A and B are skipped, so no floppy drive is probed).
///     On Android and iOS places() starts with the app's own storage, phonePlaces(): Android
///     SDL_GetAndroidInternalStoragePath and SDL_GetAndroidCachePath; iOS the sandbox's Documents
///     (SDL_GetUserFolder) and Library/Caches (under SDL_GetUserFolder(SDL_FOLDER_HOME)). What SDL
///     answers follows, less a user folder already listed there (iOS's Documents), often just "/"
///     (Android reports none of the user folders), which an app generally cannot list.
///   - formatTime(): local time through SDL_TimeToDateTime, "YYYY-MM-DD HH:MM"; the base class's
///     UTC text when SDL cannot convert it.
///   - showSystemPicker(): false on the desktop (the WidgetBox dialog opens; see setNativeDialogs
///     for the desktop's own dialogs). On Android and iOS
///     it hands the request to the platform's picker, one request at a time (false while one is
///     open), and delivers `done` through Context::post on the Context wb::App gave it; an answer
///     that comes after that Context is gone is dropped. A FileSystem made outside wb::App has no
///     Context and declines. On iOS (widgetbox::native's showDocumentPicker) Save and
///     SelectFolder pick a folder. Save answers `<folder>/<defaultName>`; with confirmOverwrite
///     (the default) a name already in the folder becomes the first free `"<stem> (1)<ext>"`,
///     `"<stem> (2)<ext>"`, ... (the extension from the last '.', unless the name starts with it),
///     so nothing is overwritten; without it an existing file is replaced. Save is declined when
///     defaultName is not a plain name (empty or blank, "." or "..", or with '/' or '\\'). Picked
///     paths stay readable and writable with plain file I/O until the process exits.
/// No SDL subsystem needs to be initialized. UI thread only.
class FileSystem final : public wb::FileSystem, public std::enable_shared_from_this<FileSystem> {
public:
    FileSystem();
    ~FileSystem() override;
    FileSystem(const FileSystem&) = delete;
    FileSystem& operator=(const FileSystem&) = delete;

    PathStyle pathStyle() const override;
    std::vector<FilePlace> places() override;
    std::optional<FileInfo> stat(std::string_view path) override;
    void listDirectory(std::string_view path, std::function<void(DirectoryListing)> done) override;
    /// SDL_CreateDirectory (which also creates missing parents); true when a folder is there
    /// afterwards, false when a file is.
    bool makeDirectory(std::string_view path) override;
    std::string formatTime(std::int64_t unixSeconds) const override;
    bool showSystemPicker(const FileDialogOptions& options,
                          std::function<void(const FileDialogResult&)> done) override;
    /// With nativeDialogs() on, the desktop's own dialog (see setNativeDialogs) over `window`;
    /// otherwise showSystemPicker(options, done).
    bool showSystemPickerFor(Window& window, const FileDialogOptions& options,
                             std::function<void(const FileDialogResult&)> done) override;

    /// The system's own open, save and folder dialogs on Windows, macOS and Linux (default off: the
    /// WidgetBox dialog). wb::openFileDialog then shows the system dialog through SDL's file dialog
    /// (Linux: the desktop portal, else zenity) for all four modes, with the title, the filters (as
    /// "*.ext" patterns; others are left out), the start folder and the default name (Linux portals
    /// start Open in the folder without the name), over the window it was opened from. That window
    /// takes no pointer, key or gamepad input until the answer (detail::InputBlockHook): releases
    /// still arrive, focus stays. The answer has the WidgetBox dialog's form: paths normalised in
    /// pathStyle(), `directory` the folder of the first path (on a cancel the start folder), the
    /// filter the system reports (Linux portals and macOS report none: the one asked for), and
    /// `done` runs once, on the UI thread, through the window's Context.
    ///   - No system dialog (Linux without a portal or zenity, a video driver without windows such
    ///     as offscreen or dummy), or an error, also one the system reports after the dialog
    ///     showed: the WidgetBox dialog opens instead with the same request. An error is never
    ///     answered as a cancel.
    ///   - One request at a time: a request while one is open answers not accepted (through the
    ///     Context) and opens nothing. A request whose window was destroyed while the system had not
    ///     answered yet is dropped, but its dialog may stay on screen (on Linux closing the parent
    ///     does not close a portal or zenity dialog): until it answers, a new request opens the
    ///     WidgetBox dialog instead of a second system dialog, and the old answer is dropped.
    ///   - Escape pressed in the blocked window gives up the request: `done` gets not accepted, the
    ///     window takes input again and the system dialog's later answer is dropped. That dialog
    ///     may still be on screen, so until it answers a new request opens the WidgetBox dialog, as
    ///     for a destroyed window. It is the way out of a dialog that never answers (a desktop
    ///     portal that crashed). On Windows and macOS the parent gets no keys while the dialog is
    ///     open, so there nothing changes.
    ///   - Saving: the system asks before replacing a file, also when confirmOverwrite is false.
    ///     When the system answers a name without an extension, FileDialogOptions::defaultExtension
    ///     (or the filter's "*.ext") is added as the WidgetBox dialog adds it; when that names an
    ///     existing file and confirmOverwrite is set, the WidgetBox Replace question comes first
    ///     (Cancel answers not accepted).
    ///   - showHidden and the icons do not apply.
    ///   - The window destroyed while the dialog is open: `done` never runs, the answer is
    ///     dropped. A FileSystem held by std::shared_ptr is kept alive by its open request; one
    ///     destroyed meanwhile (not shared) drops the answer, and the window takes input again.
    /// wb::App sets it from AppOptions::nativeFileDialogs. No effect on Android and iOS (their
    /// pickers stay, see showSystemPicker) and in a headless App, where nativeDialogs() stays false.
    ///@{
    void setNativeDialogs(bool on);
    bool nativeDialogs() const { return native_; }
    ///@}

    /// Internal (wb::App and the tests): the Context `done` is posted to, held weakly, and the
    /// platform picker requests go to (null: declined).
    void setContextLink(std::weak_ptr<detail::ContextLink> link);
    void setSystemPicker(std::unique_ptr<detail::PickerImpl> picker);
    /// Internal (tests): the picker native dialogs use instead of SDL's (null: SDL's).
    void setNativePicker(std::unique_ptr<detail::PickerImpl> picker);
    /// Internal (a headless wb::App): native dialogs stay off.
    void forbidNativeDialogs();

private:
    std::weak_ptr<detail::ContextLink> link_;
    std::unique_ptr<detail::PickerImpl> picker_;
    /// A request is open: set by showSystemPicker, cleared by the posted answer (shared with it,
    /// so the answer may outlive this FileSystem).
    std::shared_ptr<bool> open_ = std::make_shared<bool>(false);
    struct NativeRequest;
    /// A native request's answer, on the UI thread (posted).
    static void answerNative(const std::shared_ptr<NativeRequest>& request, detail::PickerAnswer answer);
    /// Escape in the request's window: answers not accepted and drops the late answer.
    static void abandonNative(const std::shared_ptr<NativeRequest>& request);
    bool native_ = false;
    bool nativeForbidden_ = false;
    std::unique_ptr<detail::PickerImpl> nativePicker_;
    /// The open native request, owned by its window's input block.
    std::weak_ptr<NativeRequest> nativeOpen_;
    /// The serial of the request SDL has not called back for yet (0: none). Shared with the
    /// pickers' answers, which may come after this FileSystem is gone; abandoning clears it too.
    std::shared_ptr<std::atomic<std::uint64_t>> awaiting_ = std::make_shared<std::atomic<std::uint64_t>>(0);
    std::uint64_t nextSerial_ = 0;
    /// Expires with this FileSystem: a native request's answer checks it.
    std::shared_ptr<char> alive_ = std::make_shared<char>();
};

/// The phone places that start places() on Android and iOS: {"Documents", documentsDir} then
/// {"Cache", cacheDir}, with their PlaceKind, each skipped when null or empty, with trailing '/' removed (a lone "/"
/// is kept). Pure.
std::vector<FilePlace> phonePlaces(const char* documentsDir, const char* cacheDir);

/// Child processes through SDL_CreateProcessWithProperties (see process.hpp for the contract).
///   - start(): args[0] is looked up on PATH; stdin and stdout are SDL's non-blocking pipes,
///     stderr a pipe only with captureStderr (else discarded). A failed launch returns null with
///     SDL's message. The child's environment is SDL_CreateEnvironment(true) taken at each start:
///     the C library's environment (setenv/putenv values reach the child), NOT the table behind
///     SDL_GetEnvironment() (SDL_SetEnvironmentVariable on that table does not). spec.environment
///     entries are added on top and override; an entry without '=' or with an empty name is
///     silently dropped.
///   - Reads map SDL_ReadIO: 0 bytes with SDL_IO_STATUS_NOT_READY is NotReady, end of file is
///     Closed (carrying any bytes read with it), an I/O error is Error. A write to an exited
///     child is Error because EPIPE comes back instead of a signal. SIGPIPE: SDL itself, inside
///     the first start() (no App needed), sets SIGPIPE to SIG_IGN for the whole process,
///     permanently, but only when it is still SIG_DFL; a handler the host installed is kept (and
///     is called on each write to a dead child, which still returns Error). Children inherit the
///     ignored SIGPIPE. A host that relies on dying of SIGPIPE sees that change after its first
///     launch.
///   - kill() and the destructor signal only the direct child (SIGKILL when forced), never its
///     descendants: a server's own subprocesses can outlive it, and nothing kills the child if
///     the host crashes (a well-behaved server exits at end of its input).
///   - Reaping: exitCode() is SDL_WaitProcess(non-blocking). The host must not set SIGCHLD to
///     SIG_IGN or reap children it did not start (waitpid(-1)), or exitCode() never arrives.
///   - The destructor kills the child (force), waits for it and destroys the SDL process.
///   - SDL_Quit: a child may outlive the App (an LSP client's transport finishing on a detached
///     thread). wb::App closes the pipes of every child still alive right before it calls
///     SDL_Quit; afterwards that child's reads report Closed and its writes Error, while kill(),
///     exitCode() and the destructor still work and touch nothing SDL_Quit released. A host that
///     calls SDL_Quit itself must destroy its children first. App also starts SDL (SDL_Init)
///     under the same lock, so a released child destroyed meanwhile never races it.
///   - After closeInput() no SDL call is made for the input. releaseThreadResources() finishes
///     the child (kill, reap, destroy) and then frees the SDL per-thread state (its error
///     buffer) of the calling thread, unless that is the main thread while SDL is initialized:
///     SDL never frees it for a thread it did not create. The LSP client's I/O thread calls it
///     as it ends; wrappers around these children must forward it.
/// On Android and iOS supported() is false and start() returns null with a message. start() may
/// be called from any thread (calls are serialized by a launcher-wide mutex, since SDL creates
/// pipes before marking them close-on-exec; a process spawned by host code at the same moment
/// is not covered). A ChildProcess is for one thread at a time. No SDL subsystem needs
/// initializing.
class ProcessLauncher final : public wb::ProcessLauncher {
public:
    ProcessLauncher() = default;

    bool supported() const override;
    std::unique_ptr<wb::ChildProcess> start(const wb::ProcessSpec& spec, std::string* error = nullptr) override;
};

#if WB_SDL3_HAS_NATIVE
/// Connects SDL windows to a native::Platform (widgetbox::native, <widgetbox/native.hpp>) the way
/// wb::App does, for an embedded host with its own loop and its own SDL windows: it supplies each
/// window's OS handles and does steps 2 to 5 of native.hpp's list (attach, refresh on the events
/// that call for it, poll, the display scale), including everything Android needs to keep the
/// host running through an activity re-creation. The host makes the native::Platform, calls
/// setWake and a first refresh(), and installs haptics() and accessibility() as it wants
/// (docs/guides/mobile.md, section 17). wb::App uses it for its own windows. Declared where
/// widgetbox::sdl3 is built with widgetbox::native (WB_SDL3_HAS_NATIVE); the host links
/// widgetbox::native too. Host thread only.
///
/// Android: a re-creation that WidgetBoxActivity keeps the host through (the
/// [mobile guide](mobile.md), section 3) needs SDL_HINT_ANDROID_ALLOW_RECREATE_ACTIVITY, which the
/// constructor sets to "1" unless the host set it already (without it SDL ends the process at the
/// new activity's onCreate, and WidgetBoxActivity then lets SDL quit as it would alone). A host
/// that wants SDL's quit sets it to "0" before constructing the link. After the re-creation SDL's activity
/// is a new Java object: poll() notices it, re-attaches the windows, which moves the native
/// module's listeners (the keyboard, the settings, the density, the screen reader) to the new
/// activity, and reports it (Polled::reattached). One link, like one native::Platform, per
/// process there.
class NativeLink {
public:
    /// What poll() did.
    struct Polled {
        /// native::Platform::poll() applied something. Independent of `reattached`, which can be
        /// true when this is false (the host's own native poll took the re-creation's post, or the
        /// activity changed before it was posted).
        bool any = false;
        /// Android: the windows were re-attached to a new activity. Never set together with
        /// `lifecycleMissed`. The host draws no frame in this loop iteration, and does not block
        /// in an event wait before its next poll(): SDL has not yet given it the pause the
        /// re-creation queued, and the old surface is gone.
        /// Usually its next event pump then brings the background events and waits for the new
        /// surface (the foreground events); when it does not, the next poll() reports
        /// `lifecycleMissed`. The host re-applies what the new activity starts without
        /// (fullscreen, the screen saver flag, the orientation) and, for a GPU window it claimed
        /// itself, claims it again (the window has a new surface). wb::App does all of this.
        bool reattached = false;
        /// Android: the poll after a `reattached` found that SDL gave the host no background
        /// events for the re-creation: a resume reached SDL's lifecycle queue before the host's
        /// next event pump (the new surface's, or the next re-creation's in its onPause) and
        /// cancelled the pause the re-creation had queued, so SDL sends neither background nor
        /// foreground for it, while the window already has its new surface. The host does now
        /// what it does on background and then foreground: it rebuilds what it built on the old
        /// surface (a swapchain, a VkSurfaceKHR, a GPU claim) and draws again. wb::App applies the
        /// four lifecycle events itself, so its lifecycle handler sees a re-creation as a
        /// background and a foreground either way. Never set together with `reattached`: when a
        /// further re-creation re-attached in the same poll, this one's pair is dropped (that
        /// re-creation's own pause or `lifecycleMissed` follows). After a park that timed out it
        /// can follow a pair the host already had, so applying it again must be harmless.
        bool lifecycleMissed = false;
    };

    /// The Context, the sdl3::Platform and the native::Platform outlive the link. Android: sets
    /// SDL_HINT_ANDROID_ALLOW_RECREATE_ACTIVITY to "1" unless the host set it (to any value: "0"
    /// opts out of surviving re-creations). Adds an SDL event watch (SDL is initialized).
    NativeLink(Context& ctx, Platform& sdl, native::Platform& native);
    /// Detaches the windows it attached (native::Platform::detach) and removes its event watch.
    ~NativeLink();
    NativeLink(const NativeLink&) = delete;
    NativeLink& operator=(const NativeLink&) = delete;

    /// Attaches `w` to the native::Platform with the OS handles of its SDL window, which `w` must
    /// be mapped to in the sdl3::Platform (openWindow, createWindow or attachWindow). The handles
    /// come from SDL's window properties, on Android SDL's activity. Does nothing for a window
    /// that is not mapped, or where SDL has no handles (the offscreen video driver). Attaching an
    /// attached window again re-attaches it.
    void attach(Window& w);
    /// The same by id, for a window the sdl3::Platform maps before the Context knows it: the
    /// sdl3::Platform's window-created handler (wb::App attaches its windows there).
    void attach(WindowId id);
    /// Detaches the window (native::Platform::detach). A host that destroys a window while the
    /// link lives calls it first.
    void detach(WindowId id);
    /// Each SDL event the host takes, once, anywhere in its event drain (it only posts a re-read,
    /// so the order does not matter; the examples call it first, before handling that may skip
    /// the rest of the drain for an event): re-reads the native settings
    /// (native::Platform::refresh) on the events after which wb::App does: the system theme
    /// changing, a window gaining focus and a display's content scale changing. The app entering
    /// the foreground is seen by the link's own event watch (SDL raises the lifecycle events only
    /// to watches) and refreshed at the next poll(). Settings the OS does not push (Windows: text
    /// size and animations) are read then.
    void processEvent(const SDL_Event& e);
    /// Each loop iteration, after the host's events and before Context::update, also while the
    /// app is in the background (Android has the host wait inside it during a re-creation):
    /// native::Platform::poll(); on Android, re-attaches the windows when SDL's activity changed;
    /// then, when native::Platform::displayDensity() changed since the link last saw it, gives it
    /// to the sdl3::Platform as every window's display scale (setDisplayScaleOverride). Only
    /// Android reports a density, so elsewhere the link never touches the override. Call it once
    /// right after the first refresh() too, so the first frame has the density. It includes
    /// native::Platform::poll() (the settings, the keyboard, the haptics, the screen reader's
    /// actions): with a link the host calls this instead of native::Platform::poll(). A host that
    /// also polls the native::Platform before calling this still gets the re-attach and the
    /// density in the same iteration, which the link checks at every poll; polled after it, the
    /// re-attach would come one iteration late, after a frame drawn on the gone surface.
    Polled poll();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
#endif

/// @}

}  // namespace wb::sdl3
