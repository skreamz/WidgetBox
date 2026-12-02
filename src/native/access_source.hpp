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
// queue and snapshots android.cpp reads (Task 9). iOS: makeIosAccessOut (access_ios.mm, Task 10).
// Tests: a fake.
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
};

// The accessibility source with `out` as its platform half: its accessibility() is a bridge that
// hands each flush to `out` with ctx; attach and detach go to `out` too. Null for a null `out`.
std::unique_ptr<Source> makeAccessSource(Context& ctx, std::shared_ptr<AccessOut> out);

// Android: the TalkBack side (android.cpp): an AndroidAccessOut (access_snapshot.hpp) whose notify
// hook hands each flush's events to Java, registered with shared->setAndroidAccess so the JNI
// natives read its snapshots.
std::shared_ptr<AccessOut> makeAndroidAccessOut(std::shared_ptr<Shared> shared);

// iOS: the VoiceOver side (access_ios.mm, Task 10, which also defines
// WB_NATIVE_IOS_ACCESS_ELEMENTS). Until then access_source.cpp gives one that ignores the events
// and reports no reader. The real one posts the reader state to `shared` (postScreenReader).
std::shared_ptr<AccessOut> makeIosAccessOut(std::shared_ptr<Shared> shared);

}  // namespace wb::native::detail
