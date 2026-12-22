// AndroidPark (src/native/android_park.hpp): the host thread's park across an Android activity
// re-creation, per process. Plain threads stand in for Android's UI thread and the host thread.
#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

#include "android_park.hpp"
#include "native_detail.hpp"

namespace nd = wb::native::detail;
using namespace std::chrono_literals;
using Outcome = nd::AndroidPark::Outcome;

namespace {

// A host thread that parks whenever the park is requested, as poll() does through Source::sync,
// until finish(). It polls in a loop instead of waiting for the wake (the wake only counts).
struct HostThread {
  nd::AndroidPark& park;
  const nd::Shared* self;
  std::atomic<bool> stop{false};
  std::atomic<int> outcome{-1};  // the first park's Outcome, -1 before one
  std::atomic<int> parks{0};     // parks ended so far
  std::thread thread;

  HostThread(nd::AndroidPark& p, const nd::Shared* s) : park(p), self(s) {
    thread = std::thread([this] {
      while (!stop.load()) {
        const Outcome o = park.parkIfRequested(self);
        if (o != Outcome::None) {
          parks.fetch_add(1);
          int none = -1;
          outcome.compare_exchange_strong(none, static_cast<int>(o));
          continue;  // parks again at the next request, as the next poll() would
        }
        std::this_thread::sleep_for(1ms);
      }
    });
  }
  // Stops the thread (no request may be outstanding) and gives its first park's Outcome.
  int finish() {
    stop.store(true);
    if (thread.joinable()) thread.join();
    return outcome.load();
  }
  ~HostThread() { finish(); }
  HostThread(const HostThread&) = delete;
  HostThread& operator=(const HostThread&) = delete;
};

std::shared_ptr<nd::Shared> sharedWithWakeCount(std::atomic<int>& wakes) {
  auto s = std::make_shared<nd::Shared>();
  s->setWake([&wakes] { wakes.fetch_add(1); });
  return s;
}

}  // namespace

TEST_CASE("AndroidPark: nothing attached in the process refuses the park") {
  nd::AndroidPark park(50ms, 50ms);
  CHECK_FALSE(park.request());
  CHECK_FALSE(park.await());
  park.release();  // no host: nothing to post, no crash
  auto s = std::make_shared<nd::Shared>();
  CHECK(park.parkIfRequested(s.get()) == Outcome::None);
}

TEST_CASE("AndroidPark: request, park, release, and the released poll sees the activity change") {
  std::atomic<int> wakes{0};
  auto s = sharedWithWakeCount(wakes);
  nd::AndroidPark park(2s, 5s);
  park.setHost(s);
  CHECK(park.parkIfRequested(s.get()) == Outcome::None);  // nothing asked
  REQUIRE(park.request());
  HostThread host(park, s.get());
  CHECK(park.await());
  CHECK(wakes.load() >= 1);  // await woke the host
  park.release();
  CHECK(host.finish() == static_cast<int>(Outcome::Released));
  CHECK(s->take().activityChanged);
}

TEST_CASE("AndroidPark: a park requested between a re-attach's stop and its new attach succeeds") {
  // The old attach's stop and the new one's start (AndroidSource::attach) leave the host
  // registered: it is set again with the same Shared, which keeps the outstanding request.
  std::atomic<int> wakes{0};
  auto s = sharedWithWakeCount(wakes);
  nd::AndroidPark park(2s, 5s);
  park.setHost(s);  // the first attach
  REQUIRE(park.request());  // the second re-creation's onPause, during the re-attach
  park.setHost(s);  // the re-attach finishes
  HostThread host(park, s.get());
  CHECK(park.await());
  park.release();
  CHECK(host.finish() == static_cast<int>(Outcome::Released));
}

TEST_CASE("AndroidPark: a host that never parks times the wait out and withdraws the request") {
  std::atomic<int> wakes{0};
  auto s = sharedWithWakeCount(wakes);
  nd::AndroidPark park(30ms, 5s);
  park.setHost(s);
  REQUIRE(park.request());
  const auto t0 = std::chrono::steady_clock::now();
  CHECK_FALSE(park.await());
  CHECK(std::chrono::steady_clock::now() - t0 >= 30ms);
  // The host carries on: its next poll does not park.
  CHECK(park.parkIfRequested(s.get()) == Outcome::None);
  CHECK_FALSE(park.await());  // nothing requested any more
}

TEST_CASE("AndroidPark: a parked host with no release runs on after the maximum") {
  auto s = std::make_shared<nd::Shared>();
  nd::AndroidPark park(2s, 40ms);
  park.setHost(s);
  REQUIRE(park.request());
  CHECK(park.parkIfRequested(s.get()) == Outcome::TimedOut);
  CHECK(park.parkIfRequested(s.get()) == Outcome::None);  // the request is spent
}

TEST_CASE("AndroidPark: a release then a new request leaves the host parked, or parked again") {
  // The next re-creation's onPause right after the new onCreate's release. Whether the host thread
  // left its wait in between is up to the scheduler: either way the new await sees it parked.
  auto s = std::make_shared<nd::Shared>();
  nd::AndroidPark park(2s, 5s);
  park.setHost(s);
  REQUIRE(park.request());
  HostThread host(park, s.get());
  REQUIRE(park.await());
  park.release();
  REQUIRE(park.request());
  CHECK(park.await());
  park.release();
  CHECK(host.finish() == static_cast<int>(Outcome::Released));
  CHECK(s->take().activityChanged);
}

TEST_CASE("AndroidPark: only the registered host parks, and clearing it ends a wait") {
  auto s = std::make_shared<nd::Shared>();
  auto other = std::make_shared<nd::Shared>();
  nd::AndroidPark park(2s, 5s);
  park.setHost(s);
  REQUIRE(park.request());
  CHECK(park.parkIfRequested(other.get()) == Outcome::None);
  park.clearHost(other.get());  // not the host: nothing changes
  std::thread ui([&] {
    std::this_thread::sleep_for(20ms);
    park.clearHost(s.get());  // the window detached while the UI thread waits
  });
  const auto t0 = std::chrono::steady_clock::now();
  CHECK_FALSE(park.await());
  CHECK(std::chrono::steady_clock::now() - t0 < 1500ms);
  ui.join();
  CHECK_FALSE(park.request());
}

TEST_CASE("AndroidPark: a host that never sees the release stays in its first park past the maximum") {
  // Each release is followed by the next request before the host can run (in one step, through
  // the test hook): the host never sees the request withdrawn, so it stays in its first park, and
  // every new request restarts the maximum (50 ms apart against a 1 s maximum, for 1.5 s: a
  // stall of up to about 0.9 s between two steps on a slow runner still passes).
  auto s = std::make_shared<nd::Shared>();
  nd::AndroidPark park(2s, 1s);
  park.setHost(s);
  REQUIRE(park.request());
  HostThread host(park, s.get());
  REQUIRE(park.await());
  const auto t0 = std::chrono::steady_clock::now();
  for (int i = 0; i < 30; ++i) {
    std::this_thread::sleep_for(50ms);
    REQUIRE(park.releaseThenRequestForTesting());
    CHECK(park.await());
    CHECK(host.parks.load() == 0);  // still in its first park
  }
  CHECK(std::chrono::steady_clock::now() - t0 >= 1500ms);
  park.release();
  CHECK(host.finish() == static_cast<int>(Outcome::Released));
  CHECK(host.parks.load() == 1);
  CHECK(s->take().activityChanged);
}
