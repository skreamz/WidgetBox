// The mobile smoke app. The Android and iOS smoke scripts drive it and wait for its log lines,
// each "WB_SMOKE ..." at INFO in SDL_LOG_CATEGORY_APPLICATION (logcat on Android, the console
// on iOS, stderr on the desktop). The marker texts are an interface: keep them in step with
// tools/mobile/android_smoke.sh and tools/mobile/ios_smoke.sh.
//
// Docking: a DockSpace holds panels A and B tabbed. Once laid out (and again whenever the numbers
// change) the app logs "dock-ready <tabX> <tabY> <dropX> <dropY>": a point on tab B's title (a quarter in from its left edge, clear of the close button) and a point in
// the stack's right side zone, in the screen's physical pixels. The Android script long-presses
// tab B and drags it there; the app logs "dock=split" (from layoutChanged) once B's stack sits
// right of A's.
//
// Beside the dock space sit a NumberField and a ColorButton (Layer 2d-1), so the editing widgets
// are built and painted on the device; the scripts inject no input into them.
//
// Beside them a read-only TextEdit (Layer 2e-1) of three lines, in the dock row (which keeps its
// share of the height, so every tap target stays where it was): once it is laid out and the next
// frame painted it, the app logs "textedit-ready" (once). No input is injected into it.
//
// Under the NumberField and the ColorButton a one-line read-only TextEdit of Lua, coloured by a
// widgetbox::code Highlighter over luaLexer() (Layer 2f-1): once a frame painted it with a
// "keyword" span on line 0, the app logs "code-ready" (once). Built without widgetbox::code
// (WB_HAVE_CODE 0), it logs "code-ready" at the first frame, so the scripts' wait holds.
//
// Effects (3c): beside the title a blue 16 x 16 box with a green glow (radius 6, strength 2) and a
// teal one that wobbles. From the third frame, when the App has a GPU renderer, the app paints
// its window again (Context::paintWindow), draws that draw list into an offscreen texture on the
// App's own GPU device with a borrowing renderer of its own, and reads back the pixel 2 layout
// units right of the glowing box, inside its halo: "effect-glow ok pixel=<r>,<g>,<b>,<a>" when
// green is lit there (at least 24 above red and blue) but below full (at most 250), otherwise
// "effect-glow fail ..." (once). Headless (no renderer) it logs "effect-glow skipped (headless)".
// Only the Android script requires "effect-glow ok"; the desktop ctest runs headless.
//
// Skins (3d): after the effect boxes a checked Checkbox styled by an in-memory theme (parseTheme,
// scoped to the checkbox with Widget::setTheme): its indicator has a looping 4-frame
// frames(texture("probe/sheet", ...)) skin and a texture("probe/tick") mark, both named through an
// app-side TextureResolver over textures the app generates. The glow probe's readback also reads
// the pixel at the indicator's centre (the borrowing renderer gets the two textures under the same
// ids) and compares it with the tick's centre texel: "skin-mark ok pixel=<r>,<g>,<b>,<a>" within 2
// per channel, otherwise "skin-mark fail ..." (once). Headless it checks that the draw data draws
// the tick texture: "skin-mark skipped (headless, drawn)" (the desktop ctest requires it).
//
// Game input (3e): a TouchControls layer (always visible) over the page holds a tiny VirtualStick
// (radius 8) at the bottom right and a ButtonPrompt (A, pinned to the Xbox family) at the bottom
// left, so no tap point of the scripts moves. At the first frame the app logs
// "input-family=<keyboard-mouse|touch|xbox|playstation|nintendo|gamepad>" (the names are local to
// this file); wb::App starts a mobile app in "touch". From the fourth frame it queues a touch Down
// and Move on the stick (after the family was logged: a touch Down switches to Touch) and, a frame
// later, logs "touch-stick ok value=<x>,<y>" (two decimals) when the stick's x is above 0.5, else
// "touch-stick fail ...", then queues the Up. Once laid out, "prompt ok" is logged when painting
// the window with the prompt shown draws more indices than with it hidden (its glyph), else
// "prompt fail ...". The desktop ctest requires all three (family keyboard-mouse), the Android
// script too (family touch).
//
// HUD (3f): over the page in a Canvas, not hit-tested (so no tap point of the scripts moves), a
// WorldAnchorLayer whose projector maps a world (x, y) straight to the viewport, holding one
// Label anchored at viewport (0.5, 0.5) by its centre; a TransientLayer with one number spawned
// (living 10 s); and a 32 x 32 Minimap at the top right over a solid green map, its player arrow
// made invisible by a theme scoped to it. The app reprojects the anchors every frame. Once the
// label is placed (and the next frame painted it) it logs "hud ok anchor=<x>,<y> transients=1"
// (the label's drawn centre, layout units, within 1 of the window's centre, and the live count),
// else "hud fail ...". The glow probe's readback also reads the pixel at the minimap's centre and
// logs "minimap ok pixel=<r>,<g>,<b>,<a>" when it is the map's green within 2 per channel, else
// "minimap fail ..."; headless it checks that the draw data draws the map texture: "minimap ok
// (headless, drawn)". The desktop ctest and the Android script require both lines.
//
// System settings (4c): "settings text-scale=<f> reduced-motion=<0|1> appearance=<unknown|light|
// dark>" (two decimals; the Context's system text scale, reduced motion and system appearance) at
// startup and whenever systemSettingsChanged leaves a different line. The desktop ctest requires
// "text-scale=1.00" and either reduced motion (the App reads the host's real setting on Windows
// and macOS, which a CI runner may have on); the iOS script requires "text-scale=1.00
// reduced-motion=0" at startup (a new simulator's defaults); the Android script resets the
// settings, then changes the font scale, the animator duration scale and night mode and waits
// for each.
//
// Keyboard (4c): "keyboard-rect=<x>,<y>,<w>,<h>" (layout units) or "keyboard-rect=none" whenever
// the window's keyboard rectangle changes. A frame later, with the probe focused and a keyboard
// up, "probe-above-keyboard=<0|1>": 1 when the bottom of the probe's text-input area (what
// keyboard avoidance keeps clear) is at most the keyboard's top - Window::kKeyboardMargin, in
// window layout units. The probe sits where the scripts tap it (80% down the screen), so the
// keyboard covers it in a full-size window unless avoidance lifts the content (on Android before
// API 35 the system shrinks the window above the keyboard instead, and the rectangle starts at its
// bottom edge).
//
// Accessibility (4e): under the title a Slider (0 to 100, at 50) named "Smoke slider". Whenever the
// "Tap" button's rectangle in the screen's physical pixels changes, the app logs
// "a11y-button-rect=<left>,<top>,<right>,<bottom>" (as "tap-point": layout units times the UI zoom
// and the window's pixels per logical unit, each edge rounded, plus where the window starts on the
// screen). The Android script dumps the window with uiautomator (which turns accessibility on, so
// the native bridge builds the tree) and finds the button (android.widget.Button, "Tap") within
// 2 px of it, the slider (android.widget.SeekBar) and the title ("WidgetBox smoke").
// On iOS (built with widgetbox::native: WB_SMOKE_IOS_A11Y_HOOK 1), with --wb-smoke-a11y, the app
// forces the screen reader on (native::detail::forceScreenReaderForTesting through
// wb::detail::AppAccess) and requests a redraw every frame until, two frames after its
// accessibility tree exists, it reads back SDL's view's real accessibilityElements array
// (native::detail::accessElementsForTesting) and logs "a11y-elements=<n> first="<label of element
// 0>" tap=<0|1>" (1: an element is labelled "Tap"), once. Elsewhere the flag logs
// "a11y-unavailable".
//
// Orientation, with --wb-smoke-orientation: the app locks landscape after five frames
// (App::setOrientation), logs "orientation landscape ok" once its window is wider than high, then
// locks portrait and logs "orientation portrait ok" once it is higher than wide.
//
// Idle (4d), with --wb-smoke-idle (which turns --wb-smoke-continuous off): nothing is focused, no
// endless animation runs (the wobbling box does not wobble, and the skinned checkbox starts
// unchecked, so its looping skin is not on screen) and nothing is injected or read back (no stick
// probe, no offscreen glow, skin or minimap readback).
// When the App's loop next blocks for good (needsRedraw() false and timeUntilNextTimer() nullopt
// after an iteration) the app logs "idle-rest frames=<n>" (App::frameCount()), once. On the next
// pointer press (finger, mouse button or pen down), seen by an SDL event watch as SDL queues it,
// before the App draws anything for it, it logs "idle-input frames-before=<n>": the frame count at
// that moment (the loop's last, which a resting loop has not changed). After the frame that input
// causes it logs "idle-redrawn frames=<n>". A frame drawn while resting with no input logs
// "idle-frame frames=<n>" (a wake that drew: the scripts fail on it).
//
// System picker (4d), with --wb-smoke-picker: at frame 10 a Save picker for "wb_smoke.txt" (a
// Text filter, "*.txt"; "picker-save-shown"). Its URI gets "wb-smoke-picker" through writeFile
// ("picker-saved=1 uri=<content://...>"), then an Open picker ("picker-open-shown"); the file it
// answers is read back with readFile ("picker-read=<contents>"); then a third, Open again
// ("picker-cancel-shown"), which the script cancels: "picker-cancelled=1". A picker the platform
// declines logs "picker-unavailable"; an unexpected answer logs "picker-fail <what>".
// On iOS (built with widgetbox::native: WB_SMOKE_IOS_PICKER_HOOK 1) simctl cannot tap in the
// picker, so the steps are only the third: at frame 10 the Open picker ("picker-cancel-shown",
// then "picker-presented=1"), which the app itself cancels 1 s later through
// native::detail::cancelDocumentPickerForTesting (the user's Cancel path): "picker-cancelled=1".
//
// Re-creation (Android), with --wb-smoke-recreate=<n>[,<gap ms>]: at frame 10 the app asks
// WidgetBoxActivity's test hook (recreateForTesting, through JNI; debuggable builds only) to
// re-create the activity n times, each next one <gap ms> after the new activity's onResume (0:
// in that onResume, right after the host's release), and logs "recreate-requested
// n=<n> gap=<gap>". Configuration changes no longer re-create the activity, so this is how the
// script re-creates it. Elsewhere it logs "recreate-unavailable". Test code, not library API.
//
// Clipboard, with --wb-smoke-clipboard (the Android script passes it with --wb-smoke-recreate):
// at frame 10 and at every "frame-after-resume" (so after each re-creation, through the new
// activity's clipboard handler) the app writes "wb-smoke-clip-<k>" (SDL_SetClipboardText), then
// reads the clipboard every frame until it holds that text: "clipboard ok n=<k>", or after 15 s
// "clipboard fail n=<k> got=<text>" (Android lets only a focused app read it, so the first reads
// after a resume may come too early). A change notice from the system after the write
// (SDL_EVENT_CLIPBOARD_UPDATE with owner false: SDL's Java listener, onPrimaryClipChanged) logs
// "clipboard-update n=<k>" once per write; Android sends it only to a focused app.
//
// Flags: --wb-smoke-continuous requests a redraw every frame; --wb-smoke-idle is the idle mode
// above; --wb-smoke-picker the system picker steps above; --wb-smoke-a11y the iOS accessibility
// read-back above; --wb-smoke-recreate the re-creation above; --wb-smoke-clipboard the clipboard
// check above; --wb-smoke-exit-after=<n> quits
// after n frames.
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <widgetbox/app.hpp>
#include <widgetbox/button_prompt.hpp>
#include <widgetbox/color.hpp>
#include <widgetbox/color_picker.hpp>
#include <widgetbox/dock.hpp>
#include <widgetbox/gesture.hpp>
#include <widgetbox/gesture_settings.hpp>
#include <widgetbox/effects.hpp>
#include <widgetbox/file_system.hpp>
#include <widgetbox/item_model.hpp>
#include <widgetbox/list_view.hpp>
#include <widgetbox/layout.hpp>
#include <widgetbox/main.hpp>
#include <widgetbox/minimap.hpp>
#include <widgetbox/number_field.hpp>
#include <widgetbox/painter.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/skin.hpp>
#include <widgetbox/tab_bar.hpp>
#include <widgetbox/text_edit.hpp>
#include <widgetbox/text_field.hpp>
#include <widgetbox/theme.hpp>
#include <widgetbox/theme_file.hpp>
#include <widgetbox/touch_controls.hpp>
#include <widgetbox/transients.hpp>

// Internal: the touch selection's edit bar, found in the window's overlay (as the core tests do).
#include "touch_selection.hpp"
#include <widgetbox/widgets.hpp>
#include <widgetbox/world_anchor.hpp>
#if WB_HAVE_CODE
#include <widgetbox/code.hpp>
#endif
#if WB_SMOKE_IOS_PICKER_HOOK || WB_SMOKE_IOS_A11Y_HOOK
#include "native_detail.hpp"  // cancelDocumentPickerForTesting, forceScreenReaderForTesting, ...
#endif
#if WB_SMOKE_IOS_A11Y_HOOK
#include <widgetbox/native.hpp>

#include "app_detail.hpp"  // wb::detail::AppAccess
#endif

#ifdef __ANDROID__
#include <jni.h>
#endif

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
// never counts as the app's Back (setBackHandler).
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

// The read-only TextEdit the script holds (step 4a). For a failed hold the log tells a lost touch
// from one taken as a tap: "edit touch down|up|cancel t=<seconds>" for each touch press event it
// sees, and "edit touch-held" when the window's touch hold reaches it.
class HoldProbeEdit : public wb::TextEdit {
public:
    using wb::TextEdit::TextEdit;

    bool handleEvent(const wb::Event& e) override {
        if (const auto* p = std::get_if<wb::PointerEvent>(&e); p && p->type == wb::PointerType::Touch) {
            const char* what = p->action == wb::PointerAction::Down   ? "down"
                               : p->action == wb::PointerAction::Up   ? "up"
                               : p->action == wb::PointerAction::Cancel ? "cancel"
                                                                        : nullptr;
            if (what && context())
                WB_SMOKE_LOG("edit touch %s t=%.3f", what, context()->time());
        }
        return wb::TextEdit::handleEvent(e);
    }

protected:
    void touchHeld(const wb::PointerEvent& e) override {
        WB_SMOKE_LOG("edit touch-held");
        wb::TextEdit::touchHeld(e);
    }
};

// Where the window's pixels start on the screen. On Android the SDL surface sits below the
// status bar (SDL reports no safe insets for it), while `input` injects screen pixels, so this
// asks the view (SDLActivity.mSurface.getLocationOnScreen). Elsewhere, and on any failure, 0, 0.
struct ScreenOffset {
    int x = 0, y = 0;
};
ScreenOffset windowOnScreen() {
    ScreenOffset o;
#ifdef __ANDROID__
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());  // a local reference
    if (!env || !activity) return o;
    jclass cls = env->GetObjectClass(activity);
    jfieldID field = env->GetStaticFieldID(cls, "mSurface", "Lorg/libsdl/app/SDLSurface;");
    jobject surface = field ? env->GetStaticObjectField(cls, field) : nullptr;
    if (surface && !env->ExceptionCheck()) {
        jclass viewCls = env->GetObjectClass(surface);
        jmethodID where = env->GetMethodID(viewCls, "getLocationOnScreen", "([I)V");
        jintArray xy = where ? env->NewIntArray(2) : nullptr;
        if (xy) {
            env->CallVoidMethod(surface, where, xy);
            jint v[2] = {0, 0};
            if (!env->ExceptionCheck()) {
                env->GetIntArrayRegion(xy, 0, 2, v);
                o = {v[0], v[1]};
            }
            env->DeleteLocalRef(xy);
        }
        env->DeleteLocalRef(viewCls);
    }
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        o = {};
    }
    if (surface) env->DeleteLocalRef(surface);
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
#endif
    return o;
}

// A solid 16 x 16 box, drawn through the effect layer set on it (glow or wobble).
class EffectBox : public wb::Widget {
public:
    explicit EffectBox(wb::Color c) : color_(c) { layout().minSize = layout().maxSize = wb::Size{16, 16}; }
    wb::Size measure(wb::Size) override { return {16, 16}; }

protected:
    void paintContent(wb::Painter& p) override { p.fillRect(bounds(), color_); }

private:
    wb::Color color_;
};

// A texture the readback's renderer gets under the same id as on the App's renderer.
struct ProbeTexture {
    wb::TextureId id;
    wb::TextureDesc desc;
    std::span<const std::byte> pixels;
};
struct ProbePoint {
    Uint32 x = 0, y = 0;
};
constexpr std::size_t kMaxProbePoints = 3;

// Draws `frame` into a cleared (opaque black) R8G8B8A8 texture on `device` with a borrowing
// renderer of its own and reads back the pixels at `points` (at most kMaxProbePoints). The
// renderer knows the Context's built-in white and `textures`; other textures the Context made on
// the App's renderer (glyphs) are unknown to it and skipped; plain fills and layers draw. Throws
// on an SDL failure.
std::vector<std::array<std::uint8_t, 4>> readBack(SDL_GPUDevice* device, const wb::FrameOutput& frame,
                                                  std::span<const ProbeTexture> textures,
                                                  std::span<const ProbePoint> points) {
    auto fail = [](const char* what) { throw std::runtime_error(std::string(what) + ": " + SDL_GetError()); };
    if (points.empty() || points.size() > kMaxProbePoints) throw std::runtime_error("readBack: bad point count");
    std::unique_ptr<wb::sdl3::Renderer> r = wb::sdl3::Renderer::createBorrowing(device);
    if (!r) fail("createBorrowing");
    const std::byte white[4]{std::byte{255}, std::byte{255}, std::byte{255}, std::byte{255}};
    r->createTexture(wb::TextureId{1}, {1, 1, wb::PixelFormat::RGBA8}, white);  // the Context's built-in white
    for (const ProbeTexture& t : textures) r->createTexture(t.id, t.desc, t.pixels);
    r->prepareFrame({&frame, 1});  // the layer textures, before the command buffer is open
    const auto w = static_cast<Uint32>(std::lround(frame.pixelSize.w));
    const auto h = static_cast<Uint32>(std::lround(frame.pixelSize.h));
    for (const ProbePoint& pt : points)
        if (pt.x >= w || pt.y >= h) throw std::runtime_error("a probe point is outside the window");
    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    ti.width = w;
    ti.height = h;
    ti.layer_count_or_depth = 1;
    ti.num_levels = 1;
    SDL_GPUTexture* target = SDL_CreateGPUTexture(device, &ti);
    if (!target) fail("SDL_CreateGPUTexture");
    SDL_GPUTransferBufferCreateInfo bi{};
    bi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    bi.size = static_cast<Uint32>(4 * points.size());
    SDL_GPUTransferBuffer* buffer = SDL_CreateGPUTransferBuffer(device, &bi);
    std::vector<std::array<std::uint8_t, 4>> px(points.size());
    bool ok = buffer != nullptr;
    SDL_GPUCommandBuffer* cmd = ok ? SDL_AcquireGPUCommandBuffer(device) : nullptr;
    ok = ok && cmd;
    if (ok) {
        r->beginFrame(cmd);
        r->setTarget(frame.window, {target, ti.format, w, h, true, SDL_FColor{0, 0, 0, 1}});
        r->render({&frame, 1});
        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        for (std::size_t i = 0; i < points.size(); ++i) {
            SDL_GPUTextureRegion src{};
            src.texture = target;
            src.x = points[i].x;
            src.y = points[i].y;
            src.w = 1;
            src.h = 1;
            src.d = 1;
            SDL_GPUTextureTransferInfo dst{};
            dst.transfer_buffer = buffer;
            dst.offset = static_cast<Uint32>(4 * i);
            SDL_DownloadFromGPUTexture(copy, &src, &dst);
        }
        SDL_EndGPUCopyPass(copy);
        SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
        ok = fence && SDL_WaitForGPUFences(device, true, &fence, 1);
        if (fence) SDL_ReleaseGPUFence(device, fence);
        const void* mapped = ok ? SDL_MapGPUTransferBuffer(device, buffer, false) : nullptr;
        ok = mapped != nullptr;
        if (ok) {
            const auto* b = static_cast<const std::uint8_t*>(mapped);
            for (std::size_t i = 0; i < points.size(); ++i)
                px[i] = {b[4 * i], b[4 * i + 1], b[4 * i + 2], b[4 * i + 3]};
            SDL_UnmapGPUTransferBuffer(device, buffer);
        }
    }
    const std::string error = ok ? std::string() : SDL_GetError();
    if (buffer) SDL_ReleaseGPUTransferBuffer(device, buffer);
    SDL_ReleaseGPUTexture(device, target);
    r.reset();
    if (!ok) throw std::runtime_error("the probe's readback failed: " + error);
    return px;
}

// The glow probe's verdict on the pixel in the halo: green lit, but below full.
bool haloLit(const std::array<std::uint8_t, 4>& px) {
    const int g = px[1];
    return g >= int{px[0]} + 24 && g >= int{px[2]} + 24 && g <= 250;
}

// The skin probe's textures (3d): a 16 x 16 tick (an opaque magenta diamond on transparent, so
// its centre texel and its neighbours are the same colour) and a 64 x 16 sheet of four 16 x 16
// frames in four oranges. Named "probe/tick" and "probe/sheet" through the app's resolver.
constexpr std::array<std::uint8_t, 4> kTickTexel{255, 0, 255, 255};
struct SkinProbe {
    std::vector<std::byte> tickPixels, sheetPixels;
    wb::TextureId tick{wb::TextureId::Invalid}, sheet{wb::TextureId::Invalid};
    static constexpr wb::TextureDesc kTickDesc{16, 16, wb::PixelFormat::RGBA8};
    static constexpr wb::TextureDesc kSheetDesc{64, 16, wb::PixelFormat::RGBA8};

    explicit SkinProbe(wb::Context& ctx) {
        tickPixels.resize(16 * 16 * 4);
        for (int y = 0; y < 16; ++y) {
            for (int x = 0; x < 16; ++x) {
                const bool on = std::abs(x - 7.5) + std::abs(y - 7.5) <= 6;
                for (std::size_t c = 0; c < 4; ++c)
                    tickPixels[static_cast<std::size_t>((y * 16 + x) * 4) + c] =
                        std::byte{on ? kTickTexel[c] : std::uint8_t{0}};
            }
        }
        sheetPixels.resize(64 * 16 * 4);
        for (int y = 0; y < 16; ++y) {
            for (int x = 0; x < 64; ++x) {
                const auto frame = static_cast<std::uint8_t>(x / 16);
                const std::array<std::uint8_t, 4> c{255, static_cast<std::uint8_t>(80 + 40 * frame), 0, 255};
                for (std::size_t i = 0; i < 4; ++i)
                    sheetPixels[static_cast<std::size_t>((y * 64 + x) * 4) + i] = std::byte{c[i]};
            }
        }
        tick = ctx.createTexture(kTickDesc, tickPixels);
        sheet = ctx.createTexture(kSheetDesc, sheetPixels);
    }

    // The app's resolver: the two probe names, nothing else.
    wb::TextureResolver resolver() const {
        return [tickId = tick, sheetId = sheet](std::string_view name) -> std::optional<wb::TextureRef> {
            if (name == "probe/tick") return wb::TextureRef{.texture = tickId, .textureSize = {16, 16}};
            if (name == "probe/sheet") return wb::TextureRef{.texture = sheetId, .textureSize = {64, 16}};
            return std::nullopt;
        };
    }

    std::array<ProbeTexture, 2> textures() const {
        return {ProbeTexture{tick, kTickDesc, tickPixels}, ProbeTexture{sheet, kSheetDesc, sheetPixels}};
    }
};

// The HUD probe's map (3f): 8 x 8 opaque green texels, so the minimap's centre samples green.
constexpr std::array<std::uint8_t, 4> kMapTexel{0, 255, 0, 255};
struct HudProbe {
    std::vector<std::byte> mapPixels;
    wb::TextureId map{wb::TextureId::Invalid};
    static constexpr wb::TextureDesc kMapDesc{8, 8, wb::PixelFormat::RGBA8};

    explicit HudProbe(wb::Context& ctx) {
        mapPixels.resize(8 * 8 * 4);
        for (std::size_t i = 0; i < mapPixels.size(); ++i) mapPixels[i] = std::byte{kMapTexel[i % 4]};
        map = ctx.createTexture(kMapDesc, mapPixels);
    }
    ProbeTexture texture() const { return {map, kMapDesc, mapPixels}; }
};

// The probe checkbox's theme: the dark theme plus the indicator's flipbook skin and tick mark.
constexpr std::string_view kSkinTheme = R"(@base dark;
Checkbox::indicator:checked {
    skin: frames(texture("probe/sheet", 0, 0, 16, 16), 4, 8, loop);
    mark: texture("probe/tick");
})";

// The indicator's centre of a Checkbox (toggles.cpp: a 16-unit box at the content's left,
// centred vertically).
wb::Vec2 indicatorCentre(const wb::Widget& box) {
    const wb::Rect c = box.bounds().inset(box.style().padding);
    return {c.x + 8, c.y + c.h / 2};
}

bool nearTexel(const std::array<std::uint8_t, 4>& px, const std::array<std::uint8_t, 4>& want) {
    for (std::size_t i = 0; i < 4; ++i)
        if (std::abs(int{px[i]} - int{want[i]}) > 2) return false;
    return true;
}

// --wb-smoke-clipboard (see the top of this file).
class ClipboardProbe {
public:
    explicit ClipboardProbe(wb::App& app) : app_(app) {
        if (!SDL_AddEventWatch(&ClipboardProbe::watch, this))
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE clipboard: no event watch: %s", SDL_GetError());
    }
    ~ClipboardProbe() { SDL_RemoveEventWatch(&ClipboardProbe::watch, this); }
    ClipboardProbe(const ClipboardProbe&) = delete;
    ClipboardProbe& operator=(const ClipboardProbe&) = delete;

    void write() {
        ++round_;
        text_ = "wb-smoke-clip-" + std::to_string(round_);
        reported_.store(false);
        noticed_.store(round_);
        if (!SDL_SetClipboardText(text_.c_str())) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE clipboard fail n=%d set: %s", round_, SDL_GetError());
            return;
        }
        pending_ = true;
        deadline_ = SDL_GetTicks() + 15000;
    }

    // Each frame: the read-back while one is pending, and the change notice.
    void step() {
        if (updates_.exchange(false) && !reported_.exchange(true))
            WB_SMOKE_LOG("clipboard-update n=%d", noticed_.load());
        if (!pending_) return;
        char* got = SDL_GetClipboardText();
        const std::string text = got ? got : "";
        SDL_free(got);
        if (text == text_) {
            pending_ = false;
            WB_SMOKE_LOG("clipboard ok n=%d", round_);
        } else if (SDL_GetTicks() > deadline_) {
            pending_ = false;
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE clipboard fail n=%d got=%s", round_, text.c_str());
        } else {
            app_.context().requestRedraw();  // read again next frame
        }
    }

private:
    // Any thread: SDL pushes Java's notice from the UI thread.
    static bool SDLCALL watch(void* self, SDL_Event* e) {
        if (e->type == SDL_EVENT_CLIPBOARD_UPDATE && !e->clipboard.owner)
            static_cast<ClipboardProbe*>(self)->updates_.store(true);
        return true;
    }

    wb::App& app_;
    int round_ = 0;
    std::string text_;
    bool pending_ = false;
    Uint64 deadline_ = 0;
    std::atomic<bool> updates_{false};
    std::atomic<bool> reported_{true};
    std::atomic<int> noticed_{0};
};

struct Flags {
    bool continuous = false;
    bool idle = false;  // wins over continuous
    bool picker = false;
    bool a11y = false;
    bool orientation = false;
    bool clipboard = false;
    int recreateCount = 0;  // --wb-smoke-recreate: 0 none
    int recreateGapMs = 0;
    std::uint64_t exitAfter = 0;  // 0: never
};

// Parses a whole non-negative decimal int; nullopt otherwise.
std::optional<int> parseCount(std::string_view s) {
    int v = 0;
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || end != s.data() + s.size() || v < 0) return std::nullopt;
    return v;
}

Flags parseFlags(int argc, char* argv[]) {
    Flags f;
    constexpr std::string_view exitAfter = "--wb-smoke-exit-after=";
    constexpr std::string_view recreate = "--wb-smoke-recreate=";
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--wb-smoke-continuous") {
            f.continuous = true;
        } else if (arg == "--wb-smoke-idle") {
            f.idle = true;
        } else if (arg == "--wb-smoke-picker") {
            f.picker = true;
        } else if (arg == "--wb-smoke-a11y") {
            f.a11y = true;
        } else if (arg == "--wb-smoke-orientation") {
            f.orientation = true;
        } else if (arg == "--wb-smoke-clipboard") {
            f.clipboard = true;
        } else if (arg.starts_with(recreate)) {
            const std::string_view spec = arg.substr(recreate.size());
            const std::size_t comma = spec.find(',');
            const std::optional<int> n = parseCount(spec.substr(0, comma));
            const std::optional<int> gap = comma == std::string_view::npos ? std::optional<int>(0)
                                                                           : parseCount(spec.substr(comma + 1));
            if (n && gap && *n > 0) {
                f.recreateCount = *n;
                f.recreateGapMs = *gap;
            } else {
                SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE ignoring %s", argv[i]);
            }
        } else if (arg.starts_with(exitAfter)) {
            const std::string_view n = arg.substr(exitAfter.size());
            std::uint64_t v = 0;
            const auto [end, ec] = std::from_chars(n.data(), n.data() + n.size(), v);
            if (ec == std::errc{} && end == n.data() + n.size()) f.exitAfter = v;
            else SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE ignoring %s", argv[i]);
        }
    }
    if (f.idle) f.continuous = false;
    return f;
}

// --wb-smoke-recreate: WidgetBoxActivity.recreateForTesting(count, gapMs), a static method of the
// activity's own class (a debuggable build's test hook; it hops to the UI thread). Whether the
// call was made.
bool requestRecreations([[maybe_unused]] int count, [[maybe_unused]] int gapMs) {
#ifdef __ANDROID__
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());  // a local reference
    if (!env || !activity) return false;
    jclass cls = env->GetObjectClass(activity);
    jmethodID hook = env->GetStaticMethodID(cls, "recreateForTesting", "(II)V");
    bool called = false;
    if (hook && !env->ExceptionCheck()) {
        env->CallStaticVoidMethod(cls, hook, static_cast<jint>(count), static_cast<jint>(gapMs));
        called = !env->ExceptionCheck();
    }
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
    return called;
#else
    return false;
#endif
}

// The idle markers (see the top of the file). step() runs on the loop's thread after every
// iteration; the event watch runs on whichever thread SDL queues the event on (Android: the UI
// thread), so the state is shared under a mutex. The watch reads the loop's last frame count,
// not App::frameCount(), which only the loop's thread may read.
class IdleProbe {
public:
    explicit IdleProbe(wb::App& app) : app_(app) {
        if (!SDL_AddEventWatch(&IdleProbe::watch, this))
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE idle watch failed: %s", SDL_GetError());
    }
    ~IdleProbe() { SDL_RemoveEventWatch(&IdleProbe::watch, this); }
    IdleProbe(const IdleProbe&) = delete;
    IdleProbe& operator=(const IdleProbe&) = delete;

    // After each iteration, just before the loop calls iterate(true) again.
    void step() {
        const std::uint64_t frames = app_.frameCount();
        const std::lock_guard lock(mutex_);
        lastFrames_ = frames;
        switch (stage_) {
            case Stage::Settling:
                if (!app_.context().needsRedraw() && !app_.context().timeUntilNextTimer()) {
                    stage_ = Stage::Resting;
                    restFrames_ = frames;
                    WB_SMOKE_LOG("idle-rest frames=%llu", static_cast<unsigned long long>(frames));
                }
                break;
            case Stage::Resting:
                if (frames > restFrames_) {
                    restFrames_ = frames;
                    WB_SMOKE_LOG("idle-frame frames=%llu", static_cast<unsigned long long>(frames));
                }
                break;
            case Stage::Input:
                if (frames > inputFrames_) {
                    stage_ = Stage::Done;
                    WB_SMOKE_LOG("idle-redrawn frames=%llu", static_cast<unsigned long long>(frames));
                }
                break;
            case Stage::Done: break;
        }
    }

private:
    enum class Stage { Settling, Resting, Input, Done };

    static bool SDLCALL watch(void* self, SDL_Event* e) {
        const Uint32 t = e->type;
        if (t == SDL_EVENT_FINGER_DOWN || t == SDL_EVENT_MOUSE_BUTTON_DOWN || t == SDL_EVENT_PEN_DOWN)
            static_cast<IdleProbe*>(self)->pressed();
        return true;
    }
    void pressed() {
        const std::lock_guard lock(mutex_);
        if (stage_ != Stage::Resting) return;
        stage_ = Stage::Input;
        inputFrames_ = lastFrames_;
        WB_SMOKE_LOG("idle-input frames-before=%llu", static_cast<unsigned long long>(inputFrames_));
    }

    wb::App& app_;
    std::mutex mutex_;
    Stage stage_ = Stage::Settling;
    std::uint64_t lastFrames_ = 0, restFrames_ = 0, inputFrames_ = 0;
};

// The appearance names of the "settings" line.
const char* appearanceName(wb::Appearance a) {
    switch (a) {
        case wb::Appearance::Unknown: return "unknown";
        case wb::Appearance::Light: return "light";
        case wb::Appearance::Dark: return "dark";
    }
    return "unknown";
}

// The family names of the "input-family=" line (local to the smoke app).
const char* familyName(wb::InputFamily f) {
    switch (f) {
        case wb::InputFamily::KeyboardMouse: return "keyboard-mouse";
        case wb::InputFamily::Touch: return "touch";
        case wb::InputFamily::Xbox: return "xbox";
        case wb::InputFamily::PlayStation: return "playstation";
        case wb::InputFamily::Nintendo: return "nintendo";
        case wb::InputFamily::Gamepad: return "gamepad";
    }
    return "unknown";
}

unsigned long long totalIndices(const wb::DrawList& dl) {
    unsigned long long n = 0;
    for (const wb::DrawCmd& c : dl.commands) n += c.indexCount;
    return n;
}

// Logs what the app performs: "haptic=<selection|light|medium|heavy>", then forwards it to the
// backend it wraps (the App's native haptics, which on Android log "WidgetBoxNative: haptic").
class LogHaptics final : public wb::HapticsBackend {
public:
    explicit LogHaptics(wb::HapticsBackend* next) : next_(next) {}
    void perform(wb::HapticFeedback f) override {
        const char* name = "heavy";
        switch (f) {
            case wb::HapticFeedback::Selection: name = "selection"; break;
            case wb::HapticFeedback::Light: name = "light"; break;
            case wb::HapticFeedback::Medium: name = "medium"; break;
            case wb::HapticFeedback::Heavy: name = "heavy"; break;
        }
        WB_SMOKE_LOG("haptic=%s", name);
        if (next_) next_->perform(f);
    }

private:
    wb::HapticsBackend* next_;
};

const char* overscrollName(wb::Overscroll o) {
    switch (o) {
        case wb::Overscroll::Platform: return "platform";
        case wb::Overscroll::Off: return "off";
        case wb::Overscroll::Bounce: return "bounce";
        case wb::Overscroll::Stretch: return "stretch";
    }
    return "unknown";
}

// The system picker steps (--wb-smoke-picker): Save, write, Open, read, then a cancelled Open (on
// iOS only the cancelled Open, cancelled by the test hook).
class PickerProbe {
public:
    PickerProbe(std::shared_ptr<wb::FileSystem> fs, wb::Context& ctx) : fs_(std::move(fs)), ctx_(ctx) {}

    void start() {
#if WB_SMOKE_IOS_PICKER_HOOK
        if (!show(wb::FileDialogMode::Open, "cancel", &cancelled)) return;
        WB_SMOKE_LOG("picker-presented=1");
        ctx_.addTimer(1.0, [] { wb::native::detail::cancelDocumentPickerForTesting(); });
#else
        show(wb::FileDialogMode::Save, "save", [this](const wb::FileDialogResult& r) { saved(r); });
#endif
    }

private:
    static constexpr std::string_view kContents = "wb-smoke-picker";

    bool show(wb::FileDialogMode mode, const char* what, std::function<void(const wb::FileDialogResult&)> done) {
        wb::FileDialogOptions o;
        o.mode = mode;
        o.filters = {{"Text", {"*.txt"}}};
        if (mode == wb::FileDialogMode::Save) o.defaultName = "wb_smoke.txt";
        if (fs_->showSystemPicker(o, std::move(done))) {
            WB_SMOKE_LOG("picker-%s-shown", what);
            return true;
        }
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE picker-unavailable %s", what);
        return false;
    }
    static void cancelled(const wb::FileDialogResult& c) {
        if (!c.accepted && c.paths.empty()) WB_SMOKE_LOG("picker-cancelled=1");
        else one(c, "cancel");  // logs picker-fail
    }
    static bool one(const wb::FileDialogResult& r, const char* what) {
        if (r.accepted && r.paths.size() == 1) return true;
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE picker-fail %s accepted=%d paths=%d", what,
                     r.accepted ? 1 : 0, static_cast<int>(r.paths.size()));
        return false;
    }
    void saved(const wb::FileDialogResult& r) {
        if (!one(r, "save")) return;
        const std::string& uri = r.paths.front();
        if (!wb::sdl3::writeFile(uri, std::as_bytes(std::span(kContents.data(), kContents.size())))) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE picker-fail write %s: %s", uri.c_str(), SDL_GetError());
            return;
        }
        WB_SMOKE_LOG("picker-saved=1 uri=%s", uri.c_str());
        show(wb::FileDialogMode::Open, "open", [this](const wb::FileDialogResult& o) { opened(o); });
    }
    void opened(const wb::FileDialogResult& r) {
        if (!one(r, "open")) return;
        const std::optional<std::string> text = wb::sdl3::readFile(r.paths.front());
        if (!text) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE picker-fail read %s: %s", r.paths.front().c_str(),
                         SDL_GetError());
            return;
        }
        WB_SMOKE_LOG("picker-read=%s", text->c_str());
        show(wb::FileDialogMode::Open, "cancel", &cancelled);
    }

    std::shared_ptr<wb::FileSystem> fs_;
    [[maybe_unused]] wb::Context& ctx_;  // the iOS hook's timer
};

// The iOS accessibility read-back (--wb-smoke-a11y, see the top of the file).
class A11yProbe {
public:
    explicit A11yProbe(wb::App& app) : app_(app) {
#if WB_SMOKE_IOS_A11Y_HOOK
        if (wb::native::Platform* p = wb::detail::AppAccess::nativePlatform(app_)) {
            wb::native::detail::forceScreenReaderForTesting(*p, true);
            return;
        }
#endif
        done_ = true;
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE a11y-unavailable");
    }

    // After every iteration.
    void step() {
        if (done_) return;
        app_.context().requestRedraw();
        if (!app_.context().accessibilityTree()) return;
        const std::uint64_t frames = app_.frameCount();
        if (!treeAt_) treeAt_ = frames;
        if (frames < *treeAt_ + 2) return;
        done_ = true;
#if WB_SMOKE_IOS_A11Y_HOOK
        SDL_Window* s = app_.platform().sdlWindow(app_.window().id());
        void* uiWindow =
            s ? SDL_GetPointerProperty(SDL_GetWindowProperties(s), SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER, nullptr) : nullptr;
        void* view = wb::native::viewOfWindow(wb::native::HandleKind::UIKit, uiWindow);
        const wb::native::detail::AccessElementsProbe probe = wb::native::detail::accessElementsForTesting(view, "Tap");
        WB_SMOKE_LOG("a11y-elements=%d first=\"%s\" tap=%d", probe.count, probe.firstLabel.c_str(),
                     probe.hasLabel ? 1 : 0);
#endif
    }

private:
    wb::App& app_;
    bool done_ = false;
    std::optional<std::uint64_t> treeAt_;  // the frame count when the tree first existed
};

int runSmoke(const Flags& flags) {
    wb::App app{"WidgetBox smoke", {480, 800}};
    LogHaptics logHaptics(app.context().haptics());
    app.context().setHaptics(&logHaptics);

    auto& page = app.window().root().add<wb::Column>();
    page.setSpacing(8).setPadding(wb::Insets::all(16));
    // The title row also holds the effect widgets (3c): a glowing box the probe reads beside, then
    // a wobbling one, 16 apart so the glow's halo and the wobble stay clear of each other. No
    // taller than the title, so the scripts' tap points stay where they were.
    auto& title = page.add<wb::Row>();
    title.setSpacing(16);
    title.add<wb::Label>("WidgetBox smoke");
    auto& glowBox = title.add<EffectBox>(wb::Color{0, 0, 255, 255});
    glowBox.setEffects(wb::Effects{.spread = wb::SpreadEffect{.color = {0, 255, 0, 255}, .radius = 6, .strength = 2}});
    glowBox.layout().crossAlign = wb::Align::Center;
    auto& wobbleBox = title.add<EffectBox>(wb::Color{0, 160, 160, 255});
    // Idle mode: no wobble (a time-driven effect ticks while drawn, an endless animation).
    if (!flags.idle)
        wobbleBox.setEffects(wb::Effects{.deform = wb::DeformEffect{.kind = wb::DeformKind::Wobble, .amplitude = 2}});
    wobbleBox.layout().crossAlign = wb::Align::Center;
    // The skinned checkbox (3d): its theme's texture() names resolve while it is parsed.
    const SkinProbe skinProbe(app.context());
    app.context().setTextureResolver(skinProbe.resolver());
    wb::ThemeParseOptions themeOptions;
    themeOptions.path = "<skin-probe>";
    themeOptions.resolveTextureName = [&ctx = app.context()](std::string_view name) {
        return ctx.resolveTextureName(name);
    };
    const wb::ThemeParseResult skinTheme = wb::parseTheme(kSkinTheme, themeOptions);
    for (const wb::ThemeDiagnostic& d : skinTheme.diagnostics)
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE skin theme: %s", d.format().c_str());
    if (!skinTheme.ok()) throw std::runtime_error("the skin probe's theme did not parse");
    // Idle mode: unchecked, so the looping skin (an endless animation) is not on screen.
    auto& skinBox = title.add<wb::Checkbox>("", !flags.idle);
    skinBox.setTheme(skinTheme.theme);
    skinBox.layout().crossAlign = wb::Align::Center;
    // Accessibility (4e): a slider the Android script finds as a SeekBar.
    auto& smokeSlider = page.add<wb::Slider>(0.0f, 100.0f, 50.0f);
    smokeSlider.setAccessibleName("Smoke slider");
    // The game input probes (3e): a touch layer over the page, so the page's layout is unchanged.
    auto& touchLayer = app.window().root().add<wb::TouchControls>();
    touchLayer.layout().anchors = {0, 0, 1, 1};
    touchLayer.setAlwaysVisible(true);
    auto& probeStick = touchLayer.add<wb::VirtualStick>();
    probeStick.setRadius(8);
    probeStick.layout().anchors = {1, 1, 1, 1};
    probeStick.layout().offsets = {-24, -24, -8, -8};
    auto& probePrompt = touchLayer.add<wb::ButtonPrompt>(wb::GamepadButton::A);
    probePrompt.setFamily(wb::InputFamily::Xbox);
    probePrompt.layout().anchors = {0, 1, 0, 1};
    probePrompt.layout().offsets = {8, -40, 40, -8};
    // The HUD probes (3f; see the top of the file), over the page and not hit-tested.
    const HudProbe hudProbe(app.context());
    // A Canvas of its own: the window's root stretches its children, so offsets need one.
    auto& hudLayer = app.window().root().add<wb::Canvas>();
    hudLayer.layout().anchors = {0, 0, 1, 1};
    auto& hudAnchors = hudLayer.add<wb::WorldAnchorLayer>();
    hudAnchors.layout().anchors = {0, 0, 1, 1};
    hudAnchors.setProjector([](wb::Vec3 p) { return std::optional<wb::Projection>(wb::Projection{{p.x, p.y}, false, 1}); });
    auto& hudPlate = hudAnchors.addAnchored<wb::Label>({.position{0.5f, 0.5f, 0}, .pivot{0.5f, 0.5f}}, "HUD");
    hudPlate.setHitTestVisible(false);
    auto& hudTransients = hudLayer.add<wb::TransientLayer>();
    hudTransients.layout().anchors = {0, 0, 1, 1};
    const wb::TransientKindId hudKind = hudTransients.addKind({.seconds = 10});
    auto& hudMap = hudLayer.add<wb::Minimap>();
    hudMap.setHitTestVisible(false);
    hudMap.layout().anchors = {1, 0, 1, 0};
    hudMap.layout().offsets = {-40, 8, -8, 40};
    hudMap.setMap(hudProbe.map, {0, 0, 100, 100}).setView({50, 50}, 0).setRange(50);
    {
        auto mapTheme = std::make_shared<wb::Theme>(app.context().theme());
        mapTheme->rule({"Minimap", "", {}, "player"}, {.background = wb::Color{0, 0, 0, 0}});
        hudMap.setTheme(mapTheme);
    }
    // The dock space, the button, the list and the probe share the spare height 1:2:1:2, so the
    // scripts' tap at 35% of the screen hits the button, their swipe between 55% and 45% the list
    // (it starts there), and their tap at 80% the probe.
    // The dock space shares its row with a column of editing widgets.
    auto& dockRow = page.add<wb::Row>();
    dockRow.setSpacing(8);
    dockRow.layout().preferred.h = 0;
    dockRow.layout().stretch = 1;
    auto& space = dockRow.add<wb::DockSpace>();
    space.layout().preferred.w = 0;
    space.layout().stretch = 1;
    auto& editors = dockRow.add<wb::Column>();
    editors.setSpacing(8);
    editors.add<wb::NumberField>(1.5).setPrefix("X").setDecimals(2);
    editors.add<wb::ColorButton>(wb::ColorF{0.2f, 0.6f, 0.9f, 0.75f});
    // One line of Lua, coloured by the code module's highlighter. As wide as the column the other
    // two make (its own width would narrow the dock space).
    auto& codeEdit = editors.add<wb::TextEdit>("local x = 1");
    codeEdit.setReadOnly(true).setHeightInLines(1, 1);
    codeEdit.layout().preferred.w = 0;
#if WB_HAVE_CODE
    wb::code::Highlighter highlighter(codeEdit, wb::code::luaLexer());
    const std::uint16_t keywordClass = codeEdit.spanClass("keyword");
    // Whether line 0 holds a keyword span ("local").
    auto codeColoured = [&] {
        for (const wb::TextSpan& span : codeEdit.lineSpans(highlighter.layer(), 0))
            if (span.cls == keywordClass) return true;
        return false;
    };
#endif
    // Narrower than its measured width, so the dock space keeps room for its two tabs.
    auto& textEdit = dockRow.add<HoldProbeEdit>("TextEdit\nread-only\nthree lines");
    textEdit.setReadOnly(true).setHeightInLines(3, 3);
    textEdit.layout().preferred.w = 112;
    textEdit.layout().stretch = 0;
    wb::DockPanel& panelA = space.addPanel("a", "Panel A");
    panelA.add<wb::Label>("A");
    wb::DockPanel& panelB = space.addPanel("b", "Panel B", {"a", wb::DockSide::Center});
    panelB.add<wb::Label>("B");
    panelA.activate();
    auto stackOf = [](const wb::DockPanel& p) { return dynamic_cast<wb::DockStack*>(p.parent()); };
    bool loggedSplit = false;
    space.onLayoutChanged([&] {
        const wb::DockStack* sa = stackOf(panelA);
        const wb::DockStack* sb = stackOf(panelB);
        if (loggedSplit || !sa || !sb || sa == sb) return;
        if (sb->bounds().x >= sa->bounds().x + sa->bounds().w - 1) {
            loggedSplit = true;
            WB_SMOKE_LOG("dock=split");
        }
    });
    auto& tap = page.add<wb::Button>("Tap");
    tap.layout().stretch = 2;
    // "counter=<n>": the taps so far, kept across an activity re-creation (the same main).
    int tapCount = 0;
    tap.onClick([&tapCount] {
        WB_SMOKE_LOG("tap");
        WB_SMOKE_LOG("counter=%d", ++tapCount);
    });
    // A held Tap button: "long-press" at Began (its haptic follows), and no click after it.
    tap.addGesture<wb::LongPressRecognizer>().longPressed.connect([](const wb::LongPressGesture& g) {
        if (g.state == wb::GestureState::Began) WB_SMOKE_LOG("long-press");
    });
    // A 10 000-row list the scripts swipe: "list-scrolled" once its offset passes one row. Where to
    // swipe it, in the screen's physical pixels (as "tap-point"): "list-swipe <x> <fromY> <toY>",
    // up from 80% to 20% of its height at its centre. Fixed screen fractions missed it on a tall
    // phone, where the Tap button above it reached past 55% of the screen.
    std::vector<std::string> rows;
    rows.reserve(10000);
    for (int i = 1; i <= 10000; ++i) rows.push_back("Row " + std::to_string(i));
    auto& list = page.add<wb::ListView>();
    list.setModel(std::make_shared<wb::StringListModel>(std::move(rows)));
    list.setAccessibleName("Rows");  // the manual TalkBack and VoiceOver checks (mobile.md, section 10)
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

    // The keyboard rectangle the native module reports, and (a frame after each change, when
    // avoidance has run) whether the probe's input area is above it.
    std::optional<std::uint64_t> keyboardRectAt;  // the frame count when it last changed
    app.window().keyboardChanged.connect([&] {
        if (const std::optional<wb::Rect> kb = app.window().keyboardLayoutRect())
            WB_SMOKE_LOG("keyboard-rect=%.0f,%.0f,%.0f,%.0f", static_cast<double>(kb->x), static_cast<double>(kb->y),
                         static_cast<double>(kb->w), static_cast<double>(kb->h));
        else
            WB_SMOKE_LOG("keyboard-rect=none");
        keyboardRectAt = app.frameCount();
    });

    // The system settings, at startup and on every change that alters the line.
    std::string lastSettings;
    auto logSettings = [&] {
        const wb::Context& c = app.context();
        char line[96];
        std::snprintf(line, sizeof line, "settings text-scale=%.2f reduced-motion=%d appearance=%s",
                      static_cast<double>(c.systemTextScale()), c.reducedMotion() ? 1 : 0,
                      appearanceName(c.systemAppearance()));
        if (lastSettings == line) return;
        lastSettings = line;
        WB_SMOKE_LOG("%s", line);
    };
    app.context().systemSettingsChanged.connect(logSettings);
    logSettings();

    bool backHandled = false;
    app.setBackHandler([&](wb::Window&) {
        if (backHandled) return false;  // the system action: Android finishes or backgrounds it
        backHandled = true;
        WB_SMOKE_LOG("back handled");
        return true;
    });

    bool awaitResumeFrame = false;
    std::uint64_t framesAtResume = 0;
    bool awaitTrimFrame = false;
    std::uint64_t framesAtTrim = 0;
    app.setLifecycleHandler([&](wb::Lifecycle e) {
        WB_SMOKE_LOG("lifecycle=%s suspended=%d", lifecycleName(e), app.context().suspended() ? 1 : 0);
        if (e == wb::Lifecycle::DidEnterForeground) {
            awaitResumeFrame = true;
            framesAtResume = app.frameCount();
        }
        // LowMemory: the App trimmed before this handler; the next frame logs
        // "frame-after-low-memory" (the app still draws).
        if (e == wb::Lifecycle::LowMemory) {
            WB_SMOKE_LOG("low-memory freed=%llu", static_cast<unsigned long long>(app.lastTrim().total()));
            awaitTrimFrame = true;
            framesAtTrim = app.frameCount();
        }
    });

    bool loggedFrame1 = false, loggedFrame10 = false, probedGlow = false;
    // The frame count at which the TextEdit was first seen laid out (its first row has a
    // rectangle); the marker follows on a later frame, which painted it.
    std::optional<std::uint64_t> textEditLaidOutAt;
    bool loggedTextEdit = false;
    bool helloHandled = false;
    std::string lastTouchSelect, lastEditBar, lastHold, lastTapPoint, lastButtonRect, lastListSwipe;
    // The same for the highlighted TextEdit, once it also holds its keyword span.
    std::optional<std::uint64_t> codeColouredAt;
    // The app's own asset (wb_add_app ASSETS): read by relative path, found through the base path on
    // the desktop, the APK on Android and the bundle on iOS.
    if (const auto asset = wb::sdl3::readFile("smoke_asset.txt"))
        WB_SMOKE_LOG("asset ok bytes=%llu", static_cast<unsigned long long>(asset->size()));
    else
        WB_SMOKE_LOG("asset missing");
    // The file system's places, labels only (paths differ per device): on phones the app's own
    // storage comes first ("places=Documents,Cache,...").
    {
        const std::vector<wb::FilePlace> places = app.fileSystem()->places();
        std::string labels;
        for (const wb::FilePlace& place : places) {
            if (!labels.empty()) labels += ',';
            labels += place.label;
        }
        WB_SMOKE_LOG("places=%s", labels.c_str());
    }
    bool loggedCode = false;
    std::string lastGeometry, lastDock;
    bool loggedFamily = false, probedPrompt = false;
    bool spawnedHud = false, loggedHud = false;
    std::optional<std::uint64_t> hudPlacedAt;  // the frame count when the HUD label was first placed
    int stickStage = 0;  // 0 not yet, 1 injected (waiting a frame), 2 done
    std::uint64_t stickInjectedAt = 0;
    constexpr std::uint64_t kStickPointer = 9001;
    // windowOnScreen() (JNI calls on Android), asked again when the geometry changes and every
    // 30 frames: Android can move the surface below the status bar after the first frames
    // without SDL reporting a geometry change, which left a stale offset (CI run 48204411928).
    std::optional<ScreenOffset> screenAt;
    std::optional<PickerProbe> pickerProbe;
    if (flags.picker) pickerProbe.emplace(app.fileSystem(), app.context());
    std::optional<IdleProbe> idleProbe;
    int orientationStage = 0;  // --wb-smoke-orientation: 0 not asked, 1 landscape, 2 portrait, 3 done
    if (flags.idle) {
        WB_SMOKE_LOG("idle mode");
        idleProbe.emplace(app);
    }
    std::optional<A11yProbe> a11yProbe;
    if (flags.a11y) a11yProbe.emplace(app);
    std::optional<ClipboardProbe> clipboardProbe;
    if (flags.clipboard) clipboardProbe.emplace(app);
    while (app.iterate(true)) {
        const std::uint64_t frames = app.frameCount();
        if (frames >= 1 && !loggedFrame1) {
            loggedFrame1 = true;
            WB_SMOKE_LOG("frames=1");
        }
        if (frames >= 10 && !loggedFrame10) {
            loggedFrame10 = true;
            WB_SMOKE_LOG("frames=10");
            if (pickerProbe) pickerProbe->start();
            if (clipboardProbe) clipboardProbe->write();
            if (flags.recreateCount > 0) {
                if (requestRecreations(flags.recreateCount, flags.recreateGapMs))
                    WB_SMOKE_LOG("recreate-requested n=%d gap=%d", flags.recreateCount, flags.recreateGapMs);
                else
                    WB_SMOKE_LOG("recreate-unavailable");
            }
        }
        // The HUD (3f): the host reprojects every frame; one number, once the layer is laid out.
        hudAnchors.reproject();
        if (!spawnedHud && !hudTransients.bounds().empty()) {
            spawnedHud = true;
            hudTransients.spawnNumber(hudTransients.bounds().center(), 42, hudKind);
        }
        if (!hudPlacedAt && hudAnchors.onScreen(hudPlate)) hudPlacedAt = frames;
        if (!loggedHud && hudPlacedAt && frames > *hudPlacedAt) {
            loggedHud = true;
            const wb::Vec2 at = hudPlate.mapRectToWindow(hudPlate.bounds()).center();
            const wb::Size ws = app.window().size();
            const auto live = static_cast<unsigned long long>(hudTransients.liveCount());
            if (std::abs(at.x - ws.w / 2) <= 1 && std::abs(at.y - ws.h / 2) <= 1 && live == 1) {
                WB_SMOKE_LOG("hud ok anchor=%.0f,%.0f transients=%llu", static_cast<double>(at.x),
                             static_cast<double>(at.y), live);
            } else {
                SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE hud fail anchor=%.1f,%.1f window=%.1fx%.1f transients=%llu",
                             static_cast<double>(at.x), static_cast<double>(at.y), static_cast<double>(ws.w),
                             static_cast<double>(ws.h), live);
            }
        }
        // The family before any injected touch (that Down switches to Touch).
        if (frames >= 1 && !loggedFamily) {
            loggedFamily = true;
            WB_SMOKE_LOG("input-family=%s", familyName(app.context().inputFamily()));
            const wb::GestureSettings& gs = app.context().gestureSettings();
            WB_SMOKE_LOG("gesture-defaults long-press=%.2f double-tap=%.2f slop=%.0f overscroll=%s haptics=%d",
                         gs.longPressSeconds, gs.doubleTapSeconds, static_cast<double>(gs.touchSlop),
                         overscrollName(gs.overscroll), gs.haptics ? 1 : 0);
            WB_SMOKE_LOG("selection-handles=%s",
                         gs.selectionHandles == wb::SelectionHandles::Lollipop ? "lollipop" : "teardrop");
        }
        if (!flags.idle && loggedFamily && stickStage == 0 && frames >= 4 && !probeStick.bounds().empty()) {
            const wb::Rect sb = probeStick.bounds();
            const wb::Vec2 c = probeStick.mapToWindow({sb.x + sb.w / 2, sb.y + sb.h / 2});
            const wb::WindowId wid = app.window().id();
            wb::PointerEvent down{wb::PointerAction::Down, wb::PointerType::Touch, c, 0, kStickPointer};
            wb::PointerEvent move{wb::PointerAction::Move, wb::PointerType::Touch, {c.x + 6, c.y}, 0, kStickPointer};
            app.context().queueEvent(wid, down);
            app.context().queueEvent(wid, move);
            stickStage = 1;
            stickInjectedAt = frames;
        } else if (stickStage == 1 && frames > stickInjectedAt) {
            stickStage = 2;
            const wb::Vec2 v = probeStick.value();
            if (v.x > 0.5f && probeStick.active()) {
                WB_SMOKE_LOG("touch-stick ok value=%.2f,%.2f", static_cast<double>(v.x), static_cast<double>(v.y));
            } else {
                SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE touch-stick fail value=%.2f,%.2f active=%d",
                             static_cast<double>(v.x), static_cast<double>(v.y), probeStick.active() ? 1 : 0);
            }
            wb::PointerEvent up{wb::PointerAction::Up, wb::PointerType::Touch, {}, 0, kStickPointer};
            app.context().queueEvent(app.window().id(), up);
        }
        if (!probedPrompt && frames >= 3 && !probePrompt.bounds().empty()) {
            probedPrompt = true;
            wb::Window& w = app.window();
            const unsigned long long shown = totalIndices(app.context().paintWindow(w));
            probePrompt.setVisible(false, wb::Transition::Immediate);
            const unsigned long long hidden = totalIndices(app.context().paintWindow(w));
            probePrompt.setVisible(true, wb::Transition::Immediate);
            if (shown > hidden) {
                WB_SMOKE_LOG("prompt ok");
            } else {
                SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE prompt fail shown=%llu hidden=%llu", shown, hidden);
            }
        }
        if (!textEditLaidOutAt && !textEdit.bounds().empty() && textEdit.rectAt({0, 0}))
            textEditLaidOutAt = frames;
        if (!loggedTextEdit && textEditLaidOutAt && frames > *textEditLaidOutAt) {
            loggedTextEdit = true;
            WB_SMOKE_LOG("textedit-ready");
        }
#if WB_HAVE_CODE
        if (!codeColouredAt && !codeEdit.bounds().empty() && codeEdit.rectAt({0, 0}) && codeColoured())
            codeColouredAt = frames;
#else
        if (!codeColouredAt && frames >= 1) codeColouredAt = 0;  // nothing to wait for
#endif
        if (!loggedCode && codeColouredAt && frames > *codeColouredAt) {
            loggedCode = true;
            WB_SMOKE_LOG("code-ready");
        }
        // The glow and skin probes, once the layout has settled (see the top of the file).
        if (!flags.idle && !probedGlow && frames >= 3) {
            probedGlow = true;
            wb::Window& w = app.window();
            const wb::Vec2 tickAt = indicatorCentre(skinBox);
            const wb::Vec2 mapAt = hudMap.mapToWindow(hudMap.bounds().inset(hudMap.style().padding).center());
            if (wb::sdl3::Renderer* renderer = app.renderer()) {
                const float dpi = w.dpiScale();
                const float k = dpi * app.context().userScale();  // layout units -> pixels
                const wb::DrawList& dl = app.context().paintWindow(w);
                const wb::FrameOutput frame{w.id(), {w.size().w * dpi, w.size().h * dpi}, k, &dl};
                const wb::Rect g = glowBox.bounds();
                auto toPixel = [k](wb::Vec2 v) {
                    return ProbePoint{static_cast<Uint32>(std::floor(v.x * k)),
                                      static_cast<Uint32>(std::floor(v.y * k))};
                };
                const std::array<ProbePoint, kMaxProbePoints> points{toPixel({g.x + g.w + 2, g.y + g.h / 2}),
                                                                     toPixel(tickAt), toPixel(mapAt)};
                const std::array<ProbeTexture, 2> skinTextures = skinProbe.textures();
                const std::array<ProbeTexture, 3> textures{skinTextures[0], skinTextures[1], hudProbe.texture()};
                const std::vector<std::array<std::uint8_t, 4>> px =
                    readBack(renderer->device(), frame, textures, points);
                if (haloLit(px[0])) {
                    WB_SMOKE_LOG("effect-glow ok pixel=%d,%d,%d,%d", px[0][0], px[0][1], px[0][2], px[0][3]);
                } else {
                    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE effect-glow fail pixel=%d,%d,%d,%d at %u,%u",
                                 px[0][0], px[0][1], px[0][2], px[0][3], points[0].x, points[0].y);
                }
                if (nearTexel(px[1], kTickTexel)) {
                    WB_SMOKE_LOG("skin-mark ok pixel=%d,%d,%d,%d", px[1][0], px[1][1], px[1][2], px[1][3]);
                } else {
                    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE skin-mark fail pixel=%d,%d,%d,%d at %u,%u",
                                 px[1][0], px[1][1], px[1][2], px[1][3], points[1].x, points[1].y);
                }
                if (nearTexel(px[2], kMapTexel)) {
                    WB_SMOKE_LOG("minimap ok pixel=%d,%d,%d,%d", px[2][0], px[2][1], px[2][2], px[2][3]);
                } else {
                    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE minimap fail pixel=%d,%d,%d,%d at %u,%u",
                                 px[2][0], px[2][1], px[2][2], px[2][3], points[2].x, points[2].y);
                }
            } else {
                WB_SMOKE_LOG("effect-glow skipped (headless)");
                // No pixels headless: the draw data draws the tick texture.
                bool drawn = false;
                for (const wb::DrawCmd& c : app.context().paintWindow(w).commands)
                    drawn = drawn || (c.texture == skinProbe.tick && c.indexCount > 0);
                if (drawn) WB_SMOKE_LOG("skin-mark skipped (headless, drawn)");
                else SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE skin-mark fail (headless, not drawn)");
                bool mapDrawn = false;
                for (const wb::DrawCmd& c : app.context().paintWindow(w).commands)
                    mapDrawn = mapDrawn || (c.texture == hudProbe.map && c.indexCount > 0);
                if (mapDrawn) WB_SMOKE_LOG("minimap ok (headless, drawn)");
                else SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE minimap fail (headless, not drawn)");
            }
        }
        // Before frame-after-resume: a trim sent while in the background has logged its line by
        // the time the script sees the resume.
        if (awaitTrimFrame && frames > framesAtTrim) {
            awaitTrimFrame = false;
            WB_SMOKE_LOG("frame-after-low-memory");
        }
        if (awaitResumeFrame && frames > framesAtResume) {
            awaitResumeFrame = false;
            WB_SMOKE_LOG("frame-after-resume");
            if (clipboardProbe) clipboardProbe->write();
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
            if (frames % 30 == 0) screenAt.reset();
            if (lastGeometry != geometry) {
                lastGeometry = geometry;
                screenAt.reset();
                WB_SMOKE_LOG("%s", geometry);
            }

            // The dock points in the screen's physical pixels: layout units times the UI zoom
            // (platform logical units), times the window's pixels per logical unit, plus where the
            // window starts on the screen. Logged while A and B share a stack.
            int pw = 0, ph = 0;
            SDL_GetWindowSizeInPixels(app.platform().sdlWindow(w.id()), &pw, &ph);

            // Where to hold a word, in the screen's physical pixels: "hold-points <probeX> <probeY>
            // <editX> <editY>", the probe's left end and the first row of the read-only TextEdit.
            if (pw > 0 && !probe.bounds().empty() && !textEdit.bounds().empty()) {
                const double k = static_cast<double>(app.context().userScale()) * pw /
                                 static_cast<double>(w.size().w);
                if (!screenAt) screenAt = windowOnScreen();
                const wb::Rect pb = probe.bounds(), eb = textEdit.bounds();
                char hold[96];
                std::snprintf(hold, sizeof hold, "hold-points %ld %ld %ld %ld",
                              std::lround((pb.x + 20.0) * k) + screenAt->x,
                              std::lround((pb.y + pb.h / 2.0) * k) + screenAt->y,
                              std::lround((eb.x + 20.0) * k) + screenAt->x,
                              std::lround((eb.y + eb.h / 6.0) * k) + screenAt->y);
                if (lastHold != hold) {
                    lastHold = hold;
                    WB_SMOKE_LOG("%s", hold);
                }
            }
            // Where to tap the button, in the screen's physical pixels: "tap-point <x> <y>", its
            // centre (it moves with the density and the keyboard).
            if (pw > 0 && !tap.bounds().empty()) {
                const double k = static_cast<double>(app.context().userScale()) * pw /
                                 static_cast<double>(w.size().w);
                if (!screenAt) screenAt = windowOnScreen();
                const wb::Rect tb = tap.bounds();
                char point[64];
                std::snprintf(point, sizeof point, "tap-point %ld %ld",
                              std::lround((tb.x + tb.w / 2.0) * k) + screenAt->x,
                              std::lround((tb.y + tb.h / 2.0) * k) + screenAt->y);
                if (lastTapPoint != point) {
                    lastTapPoint = point;
                    WB_SMOKE_LOG("%s", point);
                }
                // Its rectangle, for the accessibility node's bounds.
                char rect[96];
                std::snprintf(rect, sizeof rect, "a11y-button-rect=%ld,%ld,%ld,%ld",
                              std::lround(tb.x * k) + screenAt->x, std::lround(tb.y * k) + screenAt->y,
                              std::lround((tb.x + static_cast<double>(tb.w)) * k) + screenAt->x,
                              std::lround((tb.y + static_cast<double>(tb.h)) * k) + screenAt->y);
                if (lastButtonRect != rect) {
                    lastButtonRect = rect;
                    WB_SMOKE_LOG("%s", rect);
                }
            }
            if (pw > 0 && !list.bounds().empty()) {
                const double k = static_cast<double>(app.context().userScale()) * pw /
                                 static_cast<double>(w.size().w);
                if (!screenAt) screenAt = windowOnScreen();
                const wb::Rect lb = list.bounds();
                char swipe[80];
                std::snprintf(swipe, sizeof swipe, "list-swipe %ld %ld %ld",
                              std::lround((lb.x + lb.w / 2.0) * k) + screenAt->x,
                              std::lround((lb.y + lb.h * 0.8) * k) + screenAt->y,
                              std::lround((lb.y + lb.h * 0.2) * k) + screenAt->y);
                if (lastListSwipe != swipe) {
                    lastListSwipe = swipe;
                    WB_SMOKE_LOG("%s", swipe);
                }
            }
            const wb::DockStack* sb = stackOf(panelB);
            if (!loggedSplit && sb && pw > 0 && w.size().w > 0 && stackOf(panelA) == sb) {
                const double k = static_cast<double>(app.context().userScale()) * pw /
                                 static_cast<double>(w.size().w);
                const wb::Rect tab = sb->bar().tabRect(sb->indexOfPage(panelB));
                const wb::Rect bar = sb->bar().bounds();
                const wb::Rect b = sb->bounds();
                // A quarter in from the tab's left edge, on its title: a closable panel's tab has its close
                // button at the right end, and on a narrow tab the centre lands on it (a press there
                // closes instead of dragging; seen on a 428-unit-wide phone).
                const double tabX = tab.x + tab.w / 4.0, tabY = tab.y + tab.h / 2.0;
                const double top = bar.y + bar.h;
                const double dropX = b.x + b.w * 0.9, dropY = top + (b.y + b.h - top) / 2.0;
                if (!screenAt) screenAt = windowOnScreen();
                const ScreenOffset at = *screenAt;
                char dock[96];
                std::snprintf(dock, sizeof dock, "dock-ready %ld %ld %ld %ld",
                              std::lround(tabX * k) + at.x, std::lround(tabY * k) + at.y,
                              std::lround(dropX * k) + at.x, std::lround(dropY * k) + at.y);
                if (lastDock != dock && !tab.empty()) {
                    lastDock = dock;
                    WB_SMOKE_LOG("%s", dock);
                }
            }
        }

        // Once "hello" was typed, focus the button: that stops text input and closes the
        // keyboard before the script presses Back.
        // Once only: the later touch hold on the probe's word must keep the focus.
        if (!helloHandled && probe.hasFocus() && probe.text().ends_with("hello")) {
            helloHandled = true;
            tap.focus();
        }

        // Touch selection (Layer 4b): the edit bar is open in the overlay while a touch hold's
        // selection shows. "touch-select text=<word>" once per change of the probe's selection,
        // "edit-bar items=<labels>" once per change of the read-only TextEdit's bar. After either
        // the focus moves to the button (closing the keyboard, as after "hello").
        if (probe.hasFocus() || textEdit.hasFocus()) {
            const wb::detail::EditBar* bar = nullptr;
            const auto kids = app.window().overlay().children();
            for (const auto& c : kids)
                if (const auto* b = dynamic_cast<const wb::detail::EditBar*>(c.get()); b && b->isOpen()) bar = b;
            if (bar && probe.hasFocus() && !probe.selectedText().empty()) {
                const std::string sel(probe.selectedText());
                if (sel != lastTouchSelect) {
                    lastTouchSelect = sel;
                    WB_SMOKE_LOG("touch-select text=%s", sel.c_str());
                    tap.focus();
                }
            } else if (bar && textEdit.hasFocus() && bar->itemLabels().size() > 0) {
                std::string items;
                for (const std::string_view l : bar->itemLabels()) {
                    if (!items.empty()) items += ',';
                    items += l;
                }
                if (items != lastEditBar) {
                    lastEditBar = items;
                    WB_SMOKE_LOG("edit-bar items=%s", items.c_str());
                    tap.focus();
                }
            }
        }

        if (probe.hasFocus() || awaitHidden) {
            const bool shown = SDL_ScreenKeyboardShown(app.platform().sdlWindow(app.window().id()));
            if (shown != keyboardShown) {
                keyboardShown = shown;
                WB_SMOKE_LOG("keyboard=%d", shown ? 1 : 0);
            }
            if (!shown) awaitHidden = false;
        }

        if (keyboardRectAt && frames > *keyboardRectAt) {
            keyboardRectAt.reset();
            const std::optional<wb::Rect> kb = app.window().keyboardLayoutRect();
            const std::optional<wb::TextInputArea> area = probe.textInputArea();
            if (kb && area && probe.hasFocus()) {
                const wb::Rect at = probe.mapRectToWindow(area->rect);
                const bool above = at.y + at.h <= kb->y - wb::Window::kKeyboardMargin + 0.01f;
                WB_SMOKE_LOG("probe-above-keyboard=%d", above ? 1 : 0);
            }
        }

        // --wb-smoke-orientation: landscape, then portrait, each logged once the window has it.
        if (flags.orientation) {
            const wb::Size size = app.window().size();
            if (orientationStage == 0 && frames >= 5) {
                orientationStage = 1;
                app.setOrientation(wb::ScreenOrientation::Landscape);
            } else if (orientationStage == 1 && size.w > size.h) {
                orientationStage = 2;
                WB_SMOKE_LOG("orientation landscape ok");
                app.setOrientation(wb::ScreenOrientation::Portrait);
            } else if (orientationStage == 2 && size.h > size.w) {
                orientationStage = 3;
                WB_SMOKE_LOG("orientation portrait ok");
            }
        }

        if (flags.exitAfter > 0 && frames >= flags.exitAfter) app.quit(0);
        if (flags.continuous) app.context().requestRedraw();
        if (a11yProbe) a11yProbe->step();
        if (clipboardProbe) clipboardProbe->step();
        if (idleProbe) idleProbe->step();  // last: what the next iterate(true) will see
    }
    return 0;  // every quit path (exit-after, Back, SDL_EVENT_QUIT, Terminating) quits with 0
}

}  // namespace

int main(int argc, char* argv[]) {
    // Once per process: an activity re-creation keeps this main running (the scripts count it).
    WB_SMOKE_LOG("main-start");
    int code = 1;
    try {
        code = runSmoke(parseFlags(argc, argv));
    } catch (const std::exception& e) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "WB_SMOKE error: %s", e.what());
    }
    WB_SMOKE_LOG("quit code=%d", code);
    return code;
}
