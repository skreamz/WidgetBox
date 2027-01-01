// The accessibility source of widgetbox::native (access_source.cpp) and the seam its platform half
// fills: AccessOut. Internal; includes accessibility.hpp (native_detail.hpp does not).
#pragma once

#include <memory>
#include <span>

#include <widgetbox/accessibility.hpp>

#include "native_detail.hpp"

namespace wb::native::detail {

// The platform half of the accessibility bridge: what the Source's bridge hands each flush to,
// and the window registrations it forwards. Android: AndroidAccessOut (access_snapshot.hpp), whose
// queue and snapshots android.cpp reads. iOS: makeIosAccessOut (access_ios.mm). Windows:
// makeWin32AccessOut (access_win32.cpp). macOS: makeMacAccessOut (access_mac.mm). Linux:
// makeAtspiAccessOut (access_atspi.cpp). Tests: a fake.
class AccessOut {
public:
    virtual ~AccessOut() = default;
    // Host thread, at the end of Context::update inside a DispatchGuard, with the Context the
    // Platform belongs to. Must not change widgets; the tree and the events' texts are valid only
    // during the call.
    virtual void accessibilityEvents(Context& ctx, AccessTree& tree, std::span<const AccessEvent> events) = 0;
    // Host thread: the Platform's attach and detach of a window.
    virtual void attach(WindowId, const NativeWindow&) {}
    virtual void detach(WindowId) {}
    // Host thread: the Platform's refresh (re-reads the platform's screen reader flag, Windows and
    // macOS).
    virtual void refresh() {}
};

// The accessibility source with `out` as its platform half: its accessibility() is a bridge that
// hands each flush to `out` with ctx; attach and detach go to `out` too. Null for a null `out`.
std::unique_ptr<Source> makeAccessSource(Context& ctx, std::shared_ptr<AccessOut> out);

// Android: the TalkBack side (android.cpp): an AndroidAccessOut (access_snapshot.hpp) whose notify
// hook hands each flush's events to Java, registered with shared->setAndroidAccess so the JNI
// natives read its snapshots.
std::shared_ptr<AccessOut> makeAndroidAccessOut(std::shared_ptr<Shared> shared);

// iOS: the VoiceOver side (access_ios.mm, built with WB_NATIVE_IOS_ACCESS_ELEMENTS): elements on
// each attached window's SDL view, and the reader state posted to `shared` (postScreenReader).
// Without that definition access_source.cpp gives one that ignores the events and reports no
// reader.
std::shared_ptr<AccessOut> makeIosAccessOut(std::shared_ptr<Shared> shared);

// Windows: the UI Automation side (access_win32.cpp): a SnapshotAccessOut ({leaveOutDialogTitles,
// dropNameAnnouncements}) whose providers answer WM_GETOBJECT on each attached HWND (subclassed),
// read its snapshots on any thread, post actions and the reader state to `shared`, and whose notify
// hook raises the UIA events at each flush while clients listen.
std::shared_ptr<AccessOut> makeWin32AccessOut(std::shared_ptr<Shared> shared);

// macOS: the VoiceOver side (access_mac.mm, built with WB_NATIVE_MAC_ACCESS): NSAccessibilityElements
// on each attached window's NSView, read live from the Context's tree on the main (host) thread, and
// the reader state posted to `shared` (NSWorkspace.voiceOverEnabled, or the first query of an
// attached view's accessibilityChildren).
std::shared_ptr<AccessOut> makeMacAccessOut(std::shared_ptr<Shared> shared);

// Linux (not Android): the AT-SPI side (access_atspi.cpp): a SnapshotAccessOut
// ({dropNameAnnouncements}) with one thread per Platform that serves the AT-SPI objects of its
// snapshots on the accessibility bus over the runtime-loaded libdbus (dbus_loader.hpp), posts actions and the
// reader state to `shared`, and emits the flush's events as AT-SPI signals. Without libdbus or any
// bus address there is no thread and no reader.
std::shared_ptr<AccessOut> makeAtspiAccessOut(std::shared_ptr<Shared> shared);

}  // namespace wb::native::detail
