// Internals of widgetbox::native shared by the platform files and the white-box tests.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include <widgetbox/native.hpp>

namespace wb::native::detail {

// The pending values and the wake, shared between the Platform and the OS callbacks (through a
// shared_ptr, so a callback that outlives the Platform stores into state nobody polls). Every
// member is under `mutex_`; the wake is called after it is released.
class Shared {
public:
    // Any thread. A value equal to the last one posted is dropped (nothing changed). The keyboard
    // rectangle of a window that is not attached is dropped.
    void postTextScale(float factor);
    void postReducedMotion(bool on);
    void postKeyboardRect(WindowId window, std::optional<Rect> rect);
    // Android: the activity was re-created (WidgetBoxActivity); the host re-attaches. Not
    // deduplicated: every re-creation is pending until the next take().
    void postActivityChanged();

    struct Taken {
        std::optional<float> textScale;
        std::optional<bool> reducedMotion;
        std::vector<std::pair<WindowId, std::optional<Rect>>> keyboard;
        bool activityChanged = false;
        bool empty() const { return !textScale && !reducedMotion && keyboard.empty() && !activityChanged; }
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
    void callWake(const std::shared_ptr<const std::function<void()>>& wake);

    std::mutex mutex_;
    std::optional<float> lastTextScale_, pendingTextScale_;
    std::optional<bool> lastReducedMotion_, pendingReducedMotion_;
    std::map<WindowId, KeyboardSlot> windows_;
    bool pendingActivity_ = false;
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
    static void setHapticSink(Platform& p, std::function<void(HapticFeedback)> sink);
};
struct TextScale {
    float factor;
};
struct ReducedMotion {
    bool on;
};
struct KeyboardRect {
    WindowId window;
    std::optional<Rect> rect;
};
inline void post(Platform& p, TextScale v) { PlatformAccess::shared(p).postTextScale(v.factor); }
inline void post(Platform& p, ReducedMotion v) { PlatformAccess::shared(p).postReducedMotion(v.on); }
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
};

// settings_win32.cpp, settings_apple.mm, android.cpp (the settings and the keyboard: one Java
// object reports both) or settings_none.cpp. Registers its observers.
std::unique_ptr<Source> makeSettingsSource(std::shared_ptr<Shared> shared);

// haptics_apple.mm (Apple only): the haptics of iOS and macOS.
std::unique_ptr<Source> makeHapticsSource();

// keyboard_ios.mm (iOS only, where WB_NATIVE_IOS_KEYBOARD is defined): the keyboard rectangle of
// each attached UIKit view. Registers its observers on attach.
std::unique_ptr<Source> makeKeyboardSource(std::shared_ptr<Shared> shared);

// Test hook (the iOS smoke app): dismisses the document picker showDocumentPicker is showing and
// answers its `done` as the user's Cancel does (accepted = false, no paths), exactly once. Main
// thread. Nothing when no picker is showing, and off iOS.
void cancelDocumentPickerForTesting();

}  // namespace wb::native::detail
