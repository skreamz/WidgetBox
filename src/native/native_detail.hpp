// Internals of widgetbox::native shared by the platform files and the white-box tests.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <widgetbox/native.hpp>

// Not accessibility.hpp: it brings widget.hpp into the Objective-C++ files that include this one.
// What needs the accessibility types (AccessOut, makeAccessSource with one) is in access_source.hpp.
namespace wb {
struct AccessArgs;
struct AccessNodeId;
enum class AccessAction : std::uint8_t;
}  // namespace wb

namespace wb::native::detail {

class Source;
class SnapshotAccessOut;
using AndroidAccessOut = SnapshotAccessOut;

// The pending values and the wake, shared between the Platform and the OS callbacks (through a
// shared_ptr, so a callback that outlives the Platform stores into state nobody polls). Every
// member is under `mutex_`; the wake is called after it is released.
class Shared {
public:
    // Any thread. A value equal to the last one posted is dropped (nothing changed). The keyboard
    // rectangle of a window that is not attached is dropped.
    void postTextScale(float factor);
    void postReducedMotion(bool on);
    // Android: the display's density (densityDpi / 160, as SDL computes it), read on every
    // configuration change. A value that is not finite or not above 0 is dropped.
    void postDisplayDensity(float density);
    void postKeyboardRect(WindowId window, std::optional<Rect> rect);
    // Android: the activity was re-created (WidgetBoxActivity); the host re-attaches. Not
    // deduplicated: every re-creation is pending until the next take().
    void postActivityChanged();
    // The platform's report of whether a screen reader is active (TalkBack or any enabled
    // accessibility service, VoiceOver, Switch Control). The Context sees the effective state,
    // the report or the test force (forceScreenReader), and only when it changed.
    void postScreenReader(bool active);
    // Tests and smoke apps (detail::forceScreenReaderForTesting): true makes the effective state
    // active whatever the platform reports; false lifts the force (the report applies again).
    void forceScreenReader(bool on);
    // Any thread (Android's UI thread, AT-SPI's): an action a screen reader asked for, applied by the next
    // poll() through Context::requestAccessibilityAction in the order posted. partsChange is the
    // AccessNode::partsChange of the node the reader saw: an action on a part (a row, a cell) is
    // refused when the parts changed since. It does not matter for a widget itself. The client can
    // read only the shown text: a SetText is dropped too when the node, by the time it runs, shows
    // another text than a SetText replaces (shownTextActions, asked of a fresh description).
    void postAccessAction(AccessNodeId node, AccessAction action, AccessArgs args, std::uint64_t partsChange = 0);
    // postAccessAction in two halves, for a caller that queues under a lock of its own (a UIA
    // provider, under its window's mutex, so nothing is queued after detach). Its client reads the
    // text a SetText replaces, unless `byShownText`. Queues the action
    // and returns the wake due, which the caller passes to callWake once it holds no lock (the
    // wake never runs under a lock: setWake's contract).
    [[nodiscard]] std::shared_ptr<const std::function<void()>> queueAccessAction(AccessNodeId node,
                                                                                 AccessAction action,
                                                                                 AccessArgs args,
                                                                                 std::uint64_t partsChange = 0,
                                                                                 bool byShownText = false);
    // Calls a wake queueAccessAction returned (null: none due).
    static void callWake(const std::shared_ptr<const std::function<void()>>& wake);
    // Android: the AccessOut whose snapshots the JNI natives read (android.cpp reaches it from
    // its Block's Shared, on any thread). Set by the Platform's constructor (makeAndroidAccessOut)
    // and cleared by its destructor, so a native called after the Platform went reads nothing;
    // null elsewhere.
    void setAndroidAccess(std::shared_ptr<AndroidAccessOut> out);
    std::shared_ptr<AndroidAccessOut> androidAccess();

    // A posted action, in plain fields (an AccessNodeId, an AccessAction, its AccessArgs).
    struct AccessActionRequest {
        std::uint64_t widget = 0;
        std::uint32_t part = 0;
        std::uint8_t action = 0;
        std::string text;
        int selectionStart = 0, selectionEnd = 0;
        std::uint64_t partsChange = 0;
        bool byShownText = false;
    };
    struct Taken {
        std::optional<float> textScale;
        std::optional<bool> reducedMotion;
        std::optional<float> displayDensity;
        std::vector<std::pair<WindowId, std::optional<Rect>>> keyboard;
        bool activityChanged = false;
        std::optional<bool> screenReader;
        std::vector<AccessActionRequest> accessActions;
        bool empty() const {
            return !textScale && !reducedMotion && !displayDensity && keyboard.empty() && !activityChanged && !screenReader &&
                   accessActions.empty();
        }
    };
    // Host thread: takes every pending value and re-arms the wake.
    Taken take();

    void setWake(std::function<void()> wake);
    void attachWindow(WindowId window);
    void detachWindow(WindowId window);
    bool hasWindows();
    // Any thread: calls the wake when none is due yet (work the host's next poll() picks up that
    // is not a pending value here, such as a haptic request).
    void wakeHost();

private:
    struct KeyboardSlot {
        std::optional<Rect> last;  // the last posted value
        bool posted = false;       // `last` was ever posted
        bool pending = false;      // `last` waits for take()
    };
    // Marks work and returns the wake to call after unlocking (null: none due). Under mutex_.
    std::shared_ptr<const std::function<void()>> dueWake();

    std::mutex mutex_;
    std::optional<float> lastTextScale_, pendingTextScale_;
    std::optional<bool> lastReducedMotion_, pendingReducedMotion_;
    std::optional<float> lastDisplayDensity_, pendingDisplayDensity_;
    std::map<WindowId, KeyboardSlot> windows_;
    bool pendingActivity_ = false;
    bool readerReported_ = false, readerForced_ = false;
    std::optional<bool> readerSent_;     // the effective state last made pending
    std::optional<bool> pendingReader_;
    std::vector<AccessActionRequest> pendingActions_;
    std::shared_ptr<AndroidAccessOut> androidAccess_;
    std::shared_ptr<const std::function<void()>> wake_;
    bool woken_ = false;  // a wake ran since the last take()
};

// The coalescing front of Platform::haptics() (haptics.cpp). Host thread only.
class HapticsFront final : public HapticsBackend {
public:
    HapticsFront(Context& ctx, Shared& shared) : ctx_(ctx), shared_(shared) {}
    // Records the request (at most one per kind) and wakes the host; dropped while the Context is
    // suspended or no window is attached.
    void perform(HapticFeedback f) override;
    // Sends the pending requests through `send` in the order Selection, Light, Medium, Heavy and
    // clears them; while the Context is suspended or no window is attached they are cleared
    // unsent. Returns whether any was sent.
    bool flush(const std::function<void(HapticFeedback)>& send);

private:
    Context& ctx_;
    Shared& shared_;
    bool pending_[4] = {};
};

// Test access: posts as an OS callback would; the haptic sink replaces the platform's sources as
// the receiver of what poll() sends (null restores them).
struct PlatformAccess {
    static Shared& shared(Platform& p) { return *p.shared_; }
    // The Shared itself, which outlives the Platform while anything holds it (an OS callback).
    static std::shared_ptr<Shared> sharedPtr(Platform& p) { return p.shared_; }
    static void setHapticSink(Platform& p, std::function<void(HapticFeedback)> sink);
    // Adds a source as the Platform's constructor does (an accessibility source with a fake
    // AccessOut). A source with an accessibility bridge replaces the Platform's own accessibility
    // source (Android, iOS, Windows, macOS and Linux have one), so Platform::accessibility() is the
    // added one.
    // Test-only: on Android Shared::androidAccess keeps the replaced source's out.
    // Host thread, before the first attach.
    static void addSource(Platform& p, std::unique_ptr<Source> source);
};
struct TextScale {
    float factor;
};
struct ReducedMotion {
    bool on;
};
struct DisplayDensity {
    float density;
};
struct KeyboardRect {
    WindowId window;
    std::optional<Rect> rect;
};
inline void post(Platform& p, TextScale v) { PlatformAccess::shared(p).postTextScale(v.factor); }
inline void post(Platform& p, ReducedMotion v) { PlatformAccess::shared(p).postReducedMotion(v.on); }
inline void post(Platform& p, DisplayDensity v) { PlatformAccess::shared(p).postDisplayDensity(v.density); }
inline void post(Platform& p, KeyboardRect v) { PlatformAccess::shared(p).postKeyboardRect(v.window, v.rect); }

// One platform area (system settings, the keyboard, ...). Each is implemented in its own file
// per platform; the Platform owns one of each. Host thread only.
class Source {
public:
    virtual ~Source() = default;
    // Re-reads what the OS does not push and posts it.
    virtual void refresh() {}
    virtual void attach(WindowId, const NativeWindow&) {}
    // Removes the window's registrations. A callback arriving afterwards must post nothing for
    // it (Shared drops it anyway once the window is detached).
    virtual void detach(WindowId) {}
    // Called by poll() before it takes the pending values: reads what the Context knows that the
    // OS callbacks need (Android: each attached window's logical size and pixels per logical unit,
    // to convert the keyboard's pixel height), and posts what that changes.
    virtual void sync(Context&) {}
    // Performs one haptic request now (poll() calls it for each request it sends).
    virtual void haptic(HapticFeedback) {}
    // Platform::setOrientation: whether the source passed the request to the system.
    virtual bool setOrientation(ScreenOrientation) { return false; }
    // The accessibility bridge this source provides (Platform::accessibility), or null.
    virtual AccessibilityBridge* accessibility() { return nullptr; }
};

// settings_win32.cpp, settings_apple.mm, android.cpp (the settings and the keyboard: one Java
// object reports both) or settings_none.cpp. Registers its observers.
std::unique_ptr<Source> makeSettingsSource(std::shared_ptr<Shared> shared);

// haptics_apple.mm (Apple only): the haptics of iOS and macOS.
std::unique_ptr<Source> makeHapticsSource();

// keyboard_ios.mm (iOS only, where WB_NATIVE_IOS_KEYBOARD is defined): the keyboard rectangle of
// each attached UIKit view. Registers its observers on attach.
std::unique_ptr<Source> makeKeyboardSource(std::shared_ptr<Shared> shared);

// orientation_ios.mm (iOS only, where WB_NATIVE_IOS_ORIENTATION is defined): has UIKit read the
// supported orientations again for the attached view's window.
std::unique_ptr<Source> makeOrientationSource();

// access_source.cpp (every platform): the platform's accessibility source, null where it has none
// (every platform but Android, iOS, Windows, macOS and Linux). Android: an AndroidAccessOut
// (access_snapshot.hpp), also registered with Shared::setAndroidAccess; iOS: makeIosAccessOut;
// Windows: makeWin32AccessOut; macOS: makeMacAccessOut; Linux: makeAtspiAccessOut
// (access_source.hpp).
std::unique_ptr<Source> makeAccessSource(Context& ctx, std::shared_ptr<Shared> shared);

// Tests and smoke apps: forces the effective screen reader state active (true) or lifts the
// force (false); applied at the Platform's next poll() (Shared::forceScreenReader).
void forceScreenReaderForTesting(Platform& p, bool on);

#if defined(_WIN32)
// Test hooks of the UI Automation bridge (access_win32.cpp), Windows only. No OS header: HWNDs are
// void*.
//   - uiaRootForTesting: the UIA root provider of a window the Platform's accessibility source
//     attached (AddRef'd), as WM_GETOBJECT would return it; null when not attached.
//   - sendGetObjectForTesting: sends WM_GETOBJECT(UiaRootObjectId) to the window (its subclassed
//     procedure answers it), returning the LRESULT.
//   - uiaEventApiForTesting: the calls the bridge raises its events through (host thread), the
//     UIA functions by default (raiseNotificationEvent null where the system lacks
//     UiaRaiseNotificationEvent). A test replaces them to record the events, and restores them.
//     The types are the SDK's as plain ones: BOOL int, HRESULT long, EVENTID, PROPERTYID and the
//     enums int, BSTR const wchar_t*.
}  // namespace wb::native::detail
struct IRawElementProviderSimple;
struct tagVARIANT;
namespace wb::native::detail {
IRawElementProviderSimple* uiaRootForTesting(Platform& p, void* hwnd);
long long sendGetObjectForTesting(void* hwnd);
struct UiaEventApi {
    int (*clientsAreListening)();
    long (*raiseAutomationEvent)(IRawElementProviderSimple* provider, int eventId);
    long (*raiseStructureChangedEvent)(IRawElementProviderSimple* provider, int changeType, int* runtimeId,
                                       int length);
    long (*raisePropertyChangedEvent)(IRawElementProviderSimple* provider, int propertyId, const tagVARIANT* oldValue,
                                      const tagVARIANT* newValue);
    long (*raiseNotificationEvent)(IRawElementProviderSimple* provider, int kind, int processing, const wchar_t* text,
                                   const wchar_t* activityId);
};
UiaEventApi& uiaEventApiForTesting();
#endif

// Test hook (the iOS smoke app's --wb-smoke-a11y, the macOS bridge test): what VoiceOver finds on a
// UIView (its real accessibilityElements array) or an NSView (its accessibilityChildren, which
// counts as a reader's query of an attached view): how many elements, element 0's
// accessibilityLabel and whether one is labelled `label`. Main thread. All empty for a null view,
// off the main thread, and off iOS and macOS (native.cpp).
struct AccessElementsProbe {
    int count = 0;
    std::string firstLabel;
    bool hasLabel = false;
};
AccessElementsProbe accessElementsForTesting(void* view, std::string_view label);

// Test hook (the iOS smoke app): dismisses the document picker showDocumentPicker is showing and
// answers its `done` as the user's Cancel does (accepted = false, no paths), exactly once. Main
// thread. Nothing when no picker is showing, and off iOS.
void cancelDocumentPickerForTesting();

}  // namespace wb::native::detail
