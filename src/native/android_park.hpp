// Android activity re-creation: the host thread's park, per process (android.cpp). A plain class,
// so the white-box tests run it on any platform.
//
// WidgetBoxActivity is re-created (a configuration change configChanges does not list) while this
// process's SDL main keeps running. The new activity's onCreate replaces SDL's lifecycle semaphore,
// so the host thread must not wait inside SDL's event pump then: from the old activity's onPause
// (or onDestroy) to the new one's onCreate it waits here instead, inside poll().
//   - request(), UI thread (onPause or onDestroy): asks the host to park at its next poll();
//     false when no host is attached in the process.
//   - await(), UI thread, right after: wakes the host and waits until it is parked (true), at most
//     the wait given; on a timeout the request is withdrawn (false).
//   - parkIfRequested(self), host thread (poll(), through Source::sync): when asked, parks until
//     release() (or the maximum, restarted by every new request).
//   - release(), UI thread (the new activity's onCreate): posts the activity change to the host's
//     Shared, so the released poll() returns true and the host re-attaches, then releases it.
//
// Why per process and not per attach: one SDL main and one host thread run per process, and the
// host re-attaches after each re-creation (stop, then start with the new activity). Java switches
// its listener handle to the new attach later, in a runnable on the UI thread. A park state that
// died with the old attach made an onPause in between (a second re-creation 0.1-0.3 s after the
// first, as API 37 sends for one density or overlay change) find nothing to park, and the app
// ended. This state outlives every re-attach: the host stays registered from its first attach to
// its detach (the window destroyed) or the Platform's destruction.
//
// The host stays parked while a request is outstanding: a release followed by a new request
// before the host thread woke (the next re-creation's onPause) keeps it parked, and await() then
// rightly sees it parked. Every member is under mutex_; the Shared's wake and post run outside it.
#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>

namespace wb::native::detail {

class Shared;

class AndroidPark {
public:
    // How long await() waits for the host to park (below Android's 5 s input-dispatch ANR; a host
    // mid-frame parks at its next poll()), and how long the host stays parked at most.
    static constexpr std::chrono::milliseconds kWait{2500};
    static constexpr std::chrono::milliseconds kMax{10000};

    explicit AndroidPark(std::chrono::milliseconds wait = kWait, std::chrono::milliseconds max = kMax)
        : wait_(wait), max_(max) {}
    AndroidPark(const AndroidPark&) = delete;
    AndroidPark& operator=(const AndroidPark&) = delete;

    // Host thread: `shared` (its Platform's) is the process's host from now on. A re-attach sets
    // the same one again and keeps an outstanding request.
    void setHost(std::shared_ptr<Shared> shared);
    // Host thread: `shared` is no longer attached (its window detached, its Platform destroyed).
    // Nothing when another Shared is the host. Withdraws an outstanding request.
    void clearHost(const Shared* shared);

    // UI thread.
    bool request();
    bool await();
    void release();

    // Tests: release() and then request() in one step, so the host thread cannot run between
    // them (the next re-creation's onPause before the released host woke). The host must stay
    // parked: it never sees the request withdrawn. Returns request()'s answer.
    bool releaseThenRequestForTesting();

    enum class Outcome : std::uint8_t { None, Released, TimedOut };
    // Host thread, `self` its Shared: None at once unless a request is outstanding and `self` is
    // the host.
    Outcome parkIfRequested(const Shared* self);

private:
    const std::chrono::milliseconds wait_, max_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::shared_ptr<Shared> host_;
    bool requested_ = false;
    bool parked_ = false;
    std::uint64_t requests_ = 0;  // every request() counts: the host's maximum restarts with one
};

}  // namespace wb::native::detail
