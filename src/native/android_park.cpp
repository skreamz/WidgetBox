// See android_park.hpp.
#include "android_park.hpp"

#include <utility>

#include "native_detail.hpp"

namespace wb::native::detail {

void AndroidPark::setHost(std::shared_ptr<Shared> shared) {
  std::lock_guard lock(mutex_);
  host_ = std::move(shared);
}

void AndroidPark::clearHost(const Shared* shared) {
  std::lock_guard lock(mutex_);
  if (!host_ || host_.get() != shared) return;
  host_.reset();
  requested_ = false;
  changed_.notify_all();  // an await() in progress returns false
}

bool AndroidPark::request() {
  std::lock_guard lock(mutex_);
  if (!host_) return false;
  requested_ = true;
  ++requests_;
  return true;
}

bool AndroidPark::await() {
  std::shared_ptr<Shared> host;
  {
    std::lock_guard lock(mutex_);
    if (!host_ || !requested_) return false;
    host = host_;
  }
  // A host waiting for its next event wakes and parks in poll(). A wake already due since its
  // last take() is not sent again, but that one is still in the host's event queue.
  host->wakeHost();
  std::unique_lock lock(mutex_);
  if (changed_.wait_for(lock, wait_, [&] { return parked_ || !host_; }) && parked_) return true;
  requested_ = false;  // too late: the host carries on, and the activity re-creation ends the app
  return false;
}

void AndroidPark::release() {
  std::shared_ptr<Shared> host;
  {
    std::lock_guard lock(mutex_);
    host = host_;
  }
  // Posted before the release, so the released host's poll() takes it.
  if (host) host->postActivityChanged();
  std::lock_guard lock(mutex_);
  requested_ = false;
  changed_.notify_all();
}

bool AndroidPark::releaseThenRequestForTesting() {
  std::shared_ptr<Shared> host;
  {
    std::lock_guard lock(mutex_);
    host = host_;
  }
  if (host) host->postActivityChanged();
  std::lock_guard lock(mutex_);
  changed_.notify_all();  // release()'s wake; the request below is in place before the host runs
  if (!host_) {
    requested_ = false;
    return false;
  }
  requested_ = true;
  ++requests_;
  return true;
}

AndroidPark::Outcome AndroidPark::parkIfRequested(const Shared* self) {
  std::unique_lock lock(mutex_);
  if (!requested_ || !host_ || host_.get() != self) return Outcome::None;
  parked_ = true;
  changed_.notify_all();
  Outcome outcome = Outcome::Released;
  for (;;) {
    const std::uint64_t seen = requests_;
    if (changed_.wait_for(lock, max_, [&] { return !requested_; })) break;
    if (requests_ == seen) {
      outcome = Outcome::TimedOut;
      break;
    }
  }
  parked_ = false;
  requested_ = false;
  return outcome;
}

}  // namespace wb::native::detail
