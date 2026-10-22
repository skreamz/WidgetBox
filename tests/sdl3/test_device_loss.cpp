#include <doctest/doctest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "app_detail.hpp"

using wb::detail::capWait;
using wb::detail::DeviceLossHost;
using wb::detail::DeviceLossPolicy;
using wb::detail::stepDeviceLoss;
using Action = DeviceLossPolicy::Action;

namespace {

// Records every call; failures() and recreate() follow the scripted values.
struct FakeHost final : DeviceLossHost {
  std::uint32_t failureCount = 0;
  bool isSuspended = false;
  bool submitted = false;  // a frame was submitted on the current device
  std::vector<bool> recreateResults;  // consumed front to back; true once exhausted
  std::vector<std::string> calls;
  int redraws = 0;

  std::uint32_t failures() override { return failureCount; }
  bool suspended() const override { return isSuspended; }
  bool frameSubmitted() override { return submitted; }
  bool recreate() override {
    calls.emplace_back("recreate");
    if (recreateResults.empty()) return true;
    const bool ok = recreateResults.front();
    recreateResults.erase(recreateResults.begin());
    return ok;
  }
  void deviceLost() override { calls.emplace_back("deviceLost"); }
  void resume() override { calls.emplace_back("resume"); }
  void notifyReset() override { calls.emplace_back("notifyReset"); }
  void requestRedraw() override { ++redraws; }
  std::string error() override { return "fake error"; }

  int count(const std::string& call) const {
    int n = 0;
    for (const auto& c : calls) n += c == call;
    return n;
  }
};

}  // namespace

TEST_CASE("DeviceLossPolicy recreates after 3 failed frames and retries 1 s apart") {
  DeviceLossPolicy p;
  CHECK_FALSE(p.pending());
  CHECK(p.onFrame(0, 0) == Action::None);
  CHECK(p.onFrame(2, 0) == Action::None);
  CHECK(p.onFrame(3, 0) == Action::Recreate);
  p.onRecreate(false, 0);
  CHECK(p.pending());
  CHECK(p.nextAttempt() == doctest::Approx(1.0));
  CHECK(p.onFrame(3, 0.5) == Action::None);
  CHECK(p.onFrame(3, 1.0) == Action::Recreate);
  // Pending: a failed re-creation retries even when no new frame failed.
  CHECK(p.onFrame(0, 1.0) == Action::Recreate);
}

TEST_CASE("DeviceLossPolicy gives up after 5 failed attempts and resets once a frame is submitted") {
  DeviceLossPolicy p;
  double now = 0;
  for (int attempt = 0; attempt < 5; ++attempt) {
    CAPTURE(attempt);
    REQUIRE(p.onFrame(3, now) == Action::Recreate);
    p.onRecreate(false, now);
    now += 1.0;
  }
  CHECK(p.onFrame(3, now) == Action::GiveUp);
  CHECK(p.onFrame(0, now + 100) == Action::GiveUp);

  DeviceLossPolicy q;
  for (int attempt = 0; attempt < 4; ++attempt) q.onRecreate(false, attempt);
  q.onRecreate(true, 4);
  CHECK_FALSE(q.pending());
  CHECK(q.onFrame(0, 4) == Action::None);
  q.onFrameSubmitted();  // the new device works: the attempts are forgiven
  CHECK(q.onFrame(3, 4) == Action::Recreate);  // a fresh loss starts again, without delay
  // After a success, five new failed attempts are needed to give up.
  for (int attempt = 0; attempt < 4; ++attempt) q.onRecreate(false, 5 + attempt);
  CHECK(q.onFrame(3, 9) == Action::Recreate);
}

TEST_CASE("stepDeviceLoss requests a redraw while failures rise, so an idle UI keeps detecting") {
  DeviceLossPolicy p;
  FakeHost h;
  std::uint32_t last = 0;
  h.failureCount = 1;
  CHECK_FALSE(stepDeviceLoss(p, h, last, 0).has_value());
  h.failureCount = 2;
  CHECK_FALSE(stepDeviceLoss(p, h, last, 0.1).has_value());
  CHECK(h.redraws == 2);
  CHECK(h.calls.empty());
  // No rise, no redraw: a stable count never spins the loop.
  CHECK_FALSE(stepDeviceLoss(p, h, last, 0.2).has_value());
  CHECK(h.redraws == 2);
}

TEST_CASE("stepDeviceLoss runs deviceLost, recreate, resume and notifyReset in that order") {
  DeviceLossPolicy p;
  FakeHost h;
  std::uint32_t last = 0;
  h.failureCount = 3;
  CHECK_FALSE(stepDeviceLoss(p, h, last, 0).has_value());
  CHECK(h.calls == std::vector<std::string>{"deviceLost", "recreate", "resume", "notifyReset"});
  CHECK_FALSE(p.pending());
}

TEST_CASE("a failed recreate returns the time to the next attempt and retries without new failures") {
  DeviceLossPolicy p;
  FakeHost h;
  std::uint32_t last = 0;
  h.failureCount = 3;
  h.recreateResults = {false};
  const auto wait = stepDeviceLoss(p, h, last, 0);
  REQUIRE(wait.has_value());
  CHECK(*wait == doctest::Approx(1.0));
  CHECK(h.calls == std::vector<std::string>{"deviceLost", "recreate"});

  h.failureCount = 0;  // a failed renderer renders nothing, so it counts nothing
  const auto later = stepDeviceLoss(p, h, last, 0.5);
  REQUIRE(later.has_value());
  CHECK(*later == doctest::Approx(0.5));
  CHECK(h.count("recreate") == 1);

  CHECK_FALSE(stepDeviceLoss(p, h, last, 1.0).has_value());
  CHECK(h.count("recreate") == 2);
  CHECK(h.count("resume") == 1);
  CHECK(h.count("notifyReset") == 1);
}

TEST_CASE("stepDeviceLoss gives up after 5 failed attempts with the documented message") {
  DeviceLossPolicy p;
  FakeHost h;
  std::uint32_t last = 0;
  h.failureCount = 3;
  h.recreateResults = {false, false, false, false, false};
  for (int attempt = 0; attempt < 4; ++attempt) CHECK(stepDeviceLoss(p, h, last, attempt).has_value());
  // The fifth failure throws at once, while error() still describes it.
  CHECK_THROWS_WITH(stepDeviceLoss(p, h, last, 4),
                    "wb::App: the GPU device was lost and could not be re-created: fake error");
  CHECK(h.count("recreate") == 5);
  CHECK(h.count("resume") == 0);
}

TEST_CASE("stepDeviceLoss waits while suspended and recovers after the app returns to the foreground") {
  DeviceLossPolicy p;
  FakeHost h;
  std::uint32_t last = 0;

  SUBCASE("a loss detected while suspended") {
    h.isSuspended = true;
    h.failureCount = 3;
    CHECK_FALSE(stepDeviceLoss(p, h, last, 0).has_value());
    CHECK(h.calls.empty());
    CHECK(h.redraws == 0);
  }
  SUBCASE("a retry pending when the app is suspended") {
    h.failureCount = 3;
    h.recreateResults = {false};
    REQUIRE(stepDeviceLoss(p, h, last, 0).has_value());
    h.calls.clear();
    h.isSuspended = true;
    // No attempt and no wake, even once the retry is due: the attempt stays pending.
    CHECK_FALSE(stepDeviceLoss(p, h, last, 5).has_value());
    CHECK(h.calls.empty());
    CHECK(p.pending());
  }

  h.isSuspended = false;
  CHECK_FALSE(stepDeviceLoss(p, h, last, 10).has_value());
  CHECK(h.calls == std::vector<std::string>{"deviceLost", "recreate", "resume", "notifyReset"});
}

TEST_CASE("a device that is re-created but never submits a frame gives up after 5 attempts") {
  DeviceLossPolicy p;
  FakeHost h;
  std::uint32_t last = 0;
  for (int attempt = 0; attempt < 5; ++attempt) {
    CAPTURE(attempt);
    h.failureCount = 3;
    CHECK_FALSE(stepDeviceLoss(p, h, last, attempt).has_value());
    h.failureCount = 0;  // the new device starts at 0, then fails every submit again
  }
  CHECK(h.count("recreate") == 5);
  CHECK(h.count("notifyReset") == 5);
  h.failureCount = 3;
  CHECK_THROWS_WITH(stepDeviceLoss(p, h, last, 5),
                    "wb::App: the GPU device was lost and could not be re-created: fake error");
  CHECK(h.count("recreate") == 5);
}

TEST_CASE("a frame submitted after a re-creation resets the attempts") {
  DeviceLossPolicy p;
  FakeHost h;
  std::uint32_t last = 0;
  for (int attempt = 0; attempt < 4; ++attempt) {
    h.failureCount = 3;
    stepDeviceLoss(p, h, last, attempt);
    h.failureCount = 0;
  }
  h.submitted = true;
  CHECK_FALSE(stepDeviceLoss(p, h, last, 4).has_value());
  h.submitted = false;
  for (int attempt = 0; attempt < 5; ++attempt) {
    h.failureCount = 3;
    CHECK_NOTHROW(stepDeviceLoss(p, h, last, 5 + attempt));
    h.failureCount = 0;
  }
  CHECK(h.count("recreate") == 9);
}

TEST_CASE("capWait folds the pending re-creation into the timer wait") {
  CHECK_FALSE(capWait(std::nullopt, std::nullopt, 10).has_value());
  CHECK(capWait(2.5, std::nullopt, 10) == 2.5);
  CHECK(capWait(std::nullopt, 11.0, 10) == doctest::Approx(1.0));
  CHECK(capWait(0.25, 11.0, 10) == 0.25);
  CHECK(capWait(5.0, 11.0, 10) == doctest::Approx(1.0));
  CHECK(capWait(5.0, 9.0, 10) == doctest::Approx(-1.0));  // overdue: waitTimeoutMs treats <= 0 as 0
  CHECK(wb::waitTimeoutMs(false, true, capWait(5.0, 10.0004, 10)) == 1);  // ceil to ms
}
