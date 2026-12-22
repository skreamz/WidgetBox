/// @file
/// widgetbox::native: what the operating system knows that SDL does not report. It reads the
/// system text size and reduced motion (and, on phones, the keyboard rectangle) and hands them to
/// the Context through its setters. Includes no OS header: handles are void* plus a kind.
///
/// What each platform reports:
///   - Windows: the text scale ("Make text bigger", `HKCU\Software\Microsoft\Accessibility`
///     TextScaleFactor) and reduced motion (SPI_GETCLIENTAREAANIMATION off), re-read on refresh().
///     Windows pushes no notification the module can observe (WM_SETTINGCHANGE is sent straight
///     to the window procedure), so a change is picked up at the host's next refresh: wb::App
///     refreshes when a window gains focus and when the app returns to the foreground, so a
///     setting changed while the app keeps focus shows at the next focus or foreground.
///   - macOS: reduced motion (NSWorkspace accessibilityDisplayShouldReduceMotion, observed). macOS
///     has no system text size: the text scale stays 1.
///   - iOS: reduced motion (UIAccessibilityIsReduceMotionEnabled) and the text scale (Dynamic
///     Type, through textScaleFromContentSizeCategory), both observed, and the keyboard rectangle
///     (UIKeyboardWillChangeFrameNotification's end frame converted into the attached view,
///     keyboardRectInBounds; none on UIKeyboardWillHideNotification). The sdl3 backend sends SDL a
///     zero-height text input area there, so SDL does not shift its view itself.
///   - Android: the text scale (the configuration's fontScale), the display's density
///     (displayDensity), reduced motion
///     (animator_duration_scale 0, observed) and the keyboard rectangle (keyboardRectFromScreen,
///     re-read when the activity's layout or the keyboard's inset animation changes), through the
///     Java class org.widgetbox.app.WidgetBoxNative (platform/android), whose natives attach
///     registers. With the manifest's adjustResize a window that is not edge to edge (API 26-34)
///     is shrunk above the keyboard, so its rectangle starts at the window's bottom edge.
///     When WidgetBoxActivity is re-created (a configuration change configChanges does not
///     list), the host thread waits inside poll() from the old activity's onPause (or onDestroy)
///     to the new one's onCreate; that poll() then returns true and the host re-attaches its
///     window with the new activity (SDL_GetAndroidActivity) and draws no frame before its next
///     SDL event pump (wb::App does both). The park belongs to the process, not to one attach:
///     a re-creation that comes while the host is still re-attaching for the previous one, or
///     before the new activity got its surface, parks it all the same, so any number of
///     re-creations, however close together, keep the app running.
///   - Linux and others: nothing. The text size and reduced motion need the D-Bus settings portal,
///     which the module does not read yet.
///
/// Haptics: Platform::haptics() is a HapticsBackend for Context::setHaptics (wb::App installs
/// it). perform records at most one pending request per kind; poll() sends them to the OS in the
/// order Selection, Light, Medium, Heavy, so the OS sees at most one request per kind per host
/// iteration. Requests made while the Context is suspended, or while no window is attached, are
/// dropped, and pending ones are dropped instead of sent when poll() finds the Context suspended.
///   - Android: View.performHapticFeedback(androidHapticConstant(f, SDK_INT)) on the SDL surface's
///     view, on the UI thread (WidgetBoxNative.haptic; a debuggable build logs
///     "WidgetBoxNative: haptic <constant> -> <result>").
///   - iOS: UISelectionFeedbackGenerator and UIImpactFeedbackGenerator (light, medium, heavy),
///     created lazily and kept, prepared again after each use.
///   - macOS: NSHapticFeedbackManager.defaultPerformer, the alignment pattern for Selection and the
///     generic one for the impacts. Hardware without a Force Touch trackpad ignores it.
///   - Windows, Linux and others: nothing.
///
/// Accessibility: Platform::accessibility() is an AccessibilityBridge for
/// Context::setAccessibilityBridge (wb::App installs it unless the app set its own), on Android,
/// iOS, Windows, macOS and Linux; null on every other platform. On Linux it is there even when
/// libdbus-1.so.3 does not load (or no bus address is set): it then never reports a reader, so no
/// tree is built. Whether a screen reader is active is the platform's report, posted from any thread and applied by poll() (Context::setScreenReaderActive),
/// as are the actions a screen reader asks for (Context::requestAccessibilityAction).
///   - Android: at each accessibility flush the host thread publishes an immutable snapshot of
///     each window's tree (pixel rects, stable virtual ids), which the Java node provider reads.
///   - iOS: the flush's events go to the UIKit side on the host (main) thread.
///   - Windows: UI Automation providers on each attached HWND (subclassed) read the same kind
///     of snapshot on UIA's threads; a reader is active while SPI_GETSCREENREADER is set (refresh)
///     or once a client asks a window for its tree (WM_GETOBJECT). Events are raised at flush time
///     while UIA clients listen.
///   - macOS: NSAccessibilityElements on each attached NSView, read live from the tree on the
///     host (main) thread; a reader is active while NSWorkspace.voiceOverEnabled is set or once a
///     client asks an attached view for its accessibilityChildren (a class-wide wrap of that getter
///     on the view's class, undone when its last view is detached). Notifications are posted at
///     flush time.
///   - Linux: an AT-SPI bridge on its own thread, over libdbus-1.so.3 loaded with dlopen (no
///     header, no link); it serves the application on the accessibility bus while the session's
///     org.a11y.Status says a reader is on (or AT_SPI_BUS_ADDRESS is set). A reader is active while
///     ScreenReaderEnabled is true or once any method call arrives on a node. Signals are emitted
///     from that thread after a flush. Screen coordinates equal window coordinates. Destroying the
///     Platform can wait up to 5 s if it lands during a blocking bus call (each is bounded at 5 s).
///
/// Threads: OS notifications may arrive on any thread. They are stored as pending values under
/// one mutex (the latest value wins), and the wake callback (setWake) tells the host to call
/// poll(), which applies them on the host's thread. Nothing else touches the Context, and nothing
/// polls on a timer.
///
/// wb::App (widgetbox::sdl3) creates one and wires it itself. An embedded host:
///   1. constructs a Platform for its Context and calls setWake with something that makes its
///      loop run poll() soon (any thread may call it; it must be cheap and thread-safe);
///   2. calls attach once per OS window (and detach before destroying the window);
///   3. calls refresh() at startup and whenever its own toolkit reports a settings change
///      (the app returning to the foreground, a window gaining focus; on Windows also
///      WM_SETTINGCHANGE if the host's window procedure sees it);
///   4. calls poll() in its loop, after its events and before Context::update;
///   5. Android: after poll(), gives displayDensity() to its backend as every window's display
///      scale (with sdl3::Platform: setDisplayScaleOverride), so the layout, text and touch sizes
///      follow a display-size change.
/// With widgetbox::sdl3, sdl3::NativeLink does steps 2, 4 and 5 for SDL windows, and on Android
/// re-attaches them after an activity re-creation.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "widgetbox/backend.hpp"
#include "widgetbox/file_system.hpp"
#include "widgetbox/geometry.hpp"

namespace wb {
class AccessibilityBridge;
class Context;
class Window;
}  // namespace wb

namespace wb::native {

/// @addtogroup mobile
/// @{

enum class HandleKind : std::uint8_t { Win32, Cocoa, UIKit, Android, X11, Wayland };

/// An OS window handle the host passes in: `kind` says which handle `handle` and `context` are.
struct NativeWindow {
    HandleKind kind;
    /// HWND, NSView*, UIView*, the Android activity jobject (a global reference the host keeps
    /// valid while attached), the X11 Window (cast), wl_surface*.
    void* handle = nullptr;
    /// JavaVM* on Android, Display* / wl_display* on Linux, else null.
    void* context = nullptr;
};

namespace detail {
class Shared;
struct PlatformAccess;  // test access (native_detail.hpp)
}

/// Host thread only, except that OS callbacks it registered run wherever the OS calls them. The
/// Platform must be destroyed before its Context. Its destructor removes every OS registration;
/// a callback already in flight then stores into state nobody polls.
class Platform {
public:
    /// Registers the system-settings observers of this platform (none on Linux).
    explicit Platform(Context& ctx);
    ~Platform();
    Platform(const Platform&) = delete;
    Platform& operator=(const Platform&) = delete;

    /// Starts reporting for `w` (its keyboard rectangle, where the platform has one). Attaching an
    /// attached window replaces its handles.
    void attach(Window& w, const NativeWindow& nw);
    /// Stops: the window's registrations are removed and its pending value dropped; a callback
    /// arriving afterwards is ignored. Unknown windows are ignored.
    void detach(Window& w);
    /// The same by id, for hosts that learn of a window before the Context registers it or after
    /// it unregistered it (a backend's create and destroy callbacks). A value for an id with no
    /// Context window is not applied.
    void attach(WindowId id, const NativeWindow& nw);
    void detach(WindowId id);
    /// Re-reads the settings now (host thread) and posts the ones that changed since the last
    /// post. Values the OS pushes by notification need no refresh.
    void refresh();
    /// Host thread: applies the pending values (Context::setSystemTextScale,
    /// setSystemReducedMotion, Window::setKeyboardRect of attached windows that still exist) and
    /// sends the pending haptics. Returns whether there were any.
    bool poll();
    /// Asks the system for an orientation (wb::App::setOrientation does it). Host thread. Returns
    /// whether the request was passed on: false on the desktop and with no window attached.
    ///   - Android: the attached activity's requested orientation (androidOrientation), set on its
    ///     UI thread. WidgetBoxActivity keeps it over the package's own setting and over what SDL
    ///     asks for later. A re-created activity needs the call again after attach.
    ///   - iOS: the orientations come from SDL's hint (SDL_HINT_ORIENTATIONS), which the host sets
    ///     first; this has UIKit read them again for the attached view's window.
    bool setOrientation(ScreenOrientation o);
    /// The haptics front (see the top of this file), for Context::setHaptics. Host thread. Lives as
    /// long as the Platform: detach it (setHaptics(nullptr)) before destroying the Platform. Does
    /// nothing where the OS has no haptics.
    HapticsBackend& haptics();
    /// The accessibility bridge (see the top of this file), for Context::setAccessibilityBridge;
    /// null where the platform has none. Host thread. Lives as long as the Platform: detach it
    /// (setAccessibilityBridge(nullptr)) before destroying the Platform.
    AccessibilityBridge* accessibility();
    /// Android: the display's density (densityDpi / 160, the factor SDL takes as the display's
    /// content scale) as of the last poll(): reported at attach and on every configuration change,
    /// so it follows a display-size change or a fold that configChanges keeps from re-creating the
    /// activity. nullopt before the first report and on every other platform. SDL 3.4.18 reads the
    /// density only at startup: the host gives this to its backend as every window's display scale
    /// (wb::App does, through sdl3::Platform::setDisplayScaleOverride). poll() returns true when it
    /// changed. Host thread.
    std::optional<float> displayDensity() const;
    /// Called from any thread, once per batch of posts until the next poll(), never under the
    /// Platform's lock. Null means no calls. A post already running may still call the previous
    /// callable after setWake returns.
    void setWake(std::function<void()> wake);

private:
    /// @cond WB_INTERNAL
    friend struct detail::PlatformAccess;
    /// @endcond
    struct Impl;
    Context& ctx_;
    std::shared_ptr<detail::Shared> shared_;
    std::unique_ptr<Impl> impl_;
};

/// The text scale of Windows' "Make text bigger" (TextScaleFactor, a percentage): 100..225 gives
/// 1..2.25, anything else 1.
float textScaleFromWindowsPercent(unsigned long percent);
/// The Dynamic Type factor of a UIContentSizeCategory string value ("UICTContentSizeCategoryL",
/// ...): the body text size of the category over 17 pt (XS 14, S 15, M 16, L 17, XL 19, XXL 21,
/// XXXL 23, AccessibilityM 28, AccessibilityL 33, AccessibilityXL 40, AccessibilityXXL 47,
/// AccessibilityXXXL 53). Unknown names (Unspecified included) give 1.
float textScaleFromContentSizeCategory(std::string_view category);
/// The keyboard rectangle of a keyboard covering the bottom `insetBottom` of a windowW x windowH
/// window: {0, windowH - inset, windowW, inset}, with the inset capped at windowH. nullopt when
/// the inset is <= 0 or any value is not finite.
std::optional<Rect> keyboardRectFromBottomInset(float windowW, float windowH, float insetBottom);
/// The keyboard rectangle in window coordinates from screen geometry (Android): a keyboard of
/// height `imeHeight` at the bottom of a screen whose bottom edge is at `screenBottom`, seen from a
/// windowW-wide window whose top is at `windowTopOnScreen`, all in one unit:
/// {0, screenBottom - imeHeight - windowTopOnScreen, windowW, imeHeight}, not clipped to the window
/// (a window the system shrank above the keyboard gets a rectangle at or below its bottom edge).
/// nullopt when imeHeight <= 0 or any value is not finite.
std::optional<Rect> keyboardRectFromScreen(float windowW, float windowTopOnScreen, float screenBottom, float imeHeight);
/// The keyboard rectangle on iOS: `keyboard`, the keyboard's end frame already converted into the
/// view's coordinates, clipped to the view's `bounds` and given relative to the bounds' top-left
/// (window coordinates). nullopt when nothing of the view is covered, when the keyboard's bottom
/// edge is more than 1 above the view's (an iPad floating, undocked or split keyboard: content is
/// not moved for it), or when any value is not finite.
std::optional<Rect> keyboardRectInBounds(Rect keyboard, Rect bounds);

/// The HapticFeedbackConstants value Android performs for `f` on API level `sdkInt`: Selection
/// CLOCK_TICK (4), Light VIRTUAL_KEY (1), Medium LONG_PRESS (0), Heavy REJECT (17) from API 30 and
/// LONG_PRESS (0) before.
int androidHapticConstant(HapticFeedback f, int sdkInt);
/// The ActivityInfo.screenOrientation value Android is asked for: Any SCREEN_ORIENTATION_UNSPECIFIED
/// (-1), Portrait SENSOR_PORTRAIT (7), Landscape SENSOR_LANDSCAPE (6).
int androidOrientation(ScreenOrientation o);
/// The Apple feedback for `f`: UISelectionFeedbackGenerator, or UIImpactFeedbackGenerator's light,
/// medium and heavy styles (on macOS: the alignment pattern for Selection, else the generic one).
enum class AppleHaptic : std::uint8_t { Selection, ImpactLight, ImpactMedium, ImpactHeavy };
AppleHaptic appleHaptic(HapticFeedback f);

/// The system document picker (iOS only). sdl3::FileSystem::showSystemPicker uses it on iOS.
struct PickerRequest {
    FileDialogMode mode = FileDialogMode::Open;
    std::vector<std::string> extensions;  ///< pickerExtensions(); empty = any
    bool many = false;
};
/// Main thread. Presents from the view's window's root view controller (from the view controller
/// it is presenting, if any). done(accepted, paths) runs on the main thread exactly once. False when
/// it cannot present (not iOS, no view, one already showing); `done` is then never called.
///   - Open and OpenMultiple: UIDocumentPickerViewController initForOpeningContentTypes:asCopy:NO,
///     the types [UTType typeWithFilenameExtension:] of each extension (an unknown extension gives
///     a dynamic "dyn." type; UTTypeItem when UTType answers nil, and for an empty list); `many`
///     sets allowsMultipleSelection.
///   - Save and SelectFolder: the same picker for one folder (UTTypeFolder). The caller builds a
///     Save's file path in it (sdl3: `<folder>/<defaultName>`).
///   - The paths are each picked URL's path. Each URL gets startAccessingSecurityScopedResource and
///     is kept in a list for the life of the process (access is never stopped), so plain file I/O
///     (sdl3::readFile and writeFile) works on its path, and inside a picked folder, until the
///     process exits.
///   - The picker is modal in presentation (modalInPresentation): a swipe down (iPhone) or a tap
///     outside the sheet (iPad) does not dismiss it, so every dismissal goes through its own
///     buttons and answers. Its Cancel gives accepted = false and no paths.
bool showDocumentPicker(void* uiView, const PickerRequest& r,
                        std::function<void(bool accepted, std::vector<std::string> paths)> done);

/// The view to attach for a window object: an NSWindow*'s contentView (Cocoa), a UIWindow*'s
/// rootViewController.view (UIKit; null without a root view controller). Other kinds return
/// `window` unchanged. Apple's are read on the main thread. A null window gives null.
void* viewOfWindow(HandleKind kind, void* window);

/// @}

}  // namespace wb::native
