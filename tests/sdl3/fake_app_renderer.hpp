#pragma once

#include <doctest/doctest.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>

#include <widgetbox/app.hpp>

#include "app_renderer.hpp"

namespace wb::sdl3::test {

// What a FakeAppRenderer does and what it was asked. The test holds it: it outlives the App and the
// renderer in it.
struct FakeAppRendererState {
  // What it answers.
  SDL_WindowFlags flags = 0;
  std::string throwIn;           // the function that throws its own name, while set
  std::optional<bool> vsyncInUse;  // instead of what was asked for
  bool reaches = true;           // present
  int missNext = 0;              // a window on the screen does not get so many of the next frames
  std::uint32_t missed = 0;      // so many it did not get in a row (missedFrames)
  std::uint32_t failures = 0;
  bool submitted = true;
  int failRecreates = 0;  // so many attempts fail, and leave it without a device
  std::size_t trimmed = 0;
  // Called in each logged function on the owner thread, with its log entry.
  std::function<void(const std::string&)> during;

  std::map<WindowId, SDL_Window*> windows;  // the claimed ones
  std::vector<WindowId> recorded;           // of them, those that wait for a device
  int alive = 0;                            // renderers that exist
  int renders = 0;                          // of the backend
  std::atomic<bool> paused{false};

  std::vector<std::string> calls() const {
    const std::lock_guard lock(mutex_);
    return calls_;
  }
  std::vector<std::string> take() {
    const std::lock_guard lock(mutex_);
    return std::exchange(calls_, {});
  }

private:
  friend class FakeAppRenderer;
  void log(std::string call) {
    const std::lock_guard lock(mutex_);
    calls_.push_back(std::move(call));
  }
  mutable std::mutex mutex_;
  std::vector<std::string> calls_;
};

// An AppRenderer without a device. It logs its calls; paused(), vsync(), missedFrames(), failures(), frameSubmitted(),
// kind() and backend(), which only ask, are left out of the log.
class FakeAppRenderer final : public wb::detail::AppRenderer {
public:
  explicit FakeAppRenderer(FakeAppRendererState& state) : state_(state) { ++state_.alive; }
  ~FakeAppRenderer() override {
    // Every window it still has must exist, and SDL.
    CHECK(SDL_WasInit(SDL_INIT_VIDEO) != 0);
    for (const auto& [id, window] : state_.windows) CHECK(isWindow(window));
    CHECK(SDL_GetCurrentThreadID() == owner_);
    state_.log("gone");  // not `during`, whose captures may be gone by now
    state_.windows.clear();
    --state_.alive;
  }

  const void* kind() const override { return &state_; }
  SDL_WindowFlags windowFlags() const override {
    owner("windowFlags");
    return state_.flags;
  }
  void open(WindowId main, SDL_Window* window, bool vsync) override {
    CHECK(isWindow(window));
    CHECK((SDL_GetWindowFlags(window) & SDL_WINDOW_HIDDEN) != 0);
    vsync_ = vsync;
    owner("open " + name(main) + (vsync ? " vsync" : " no vsync"));
    opened_ = true;
  }
  RendererBackend& backend() override {
    CHECK(opened_);
    return backend_;
  }
  void claimWindow(WindowId id, SDL_Window* window) override {
    CHECK(opened_);
    CHECK(isWindow(window));
    owner("claim " + name(id));
    state_.windows[id] = window;
    if (!device_) state_.recorded.push_back(id);
  }
  void releaseWindow(WindowId id) override {
    if (const auto it = state_.windows.find(id); it != state_.windows.end()) CHECK(isWindow(it->second));
    state_.windows.erase(id);
    std::erase(state_.recorded, id);
    owner("release " + name(id));
  }
  bool present() override {
    // One inside another presents nothing, as the interface says.
    const Depth inside(presenting_);
    owner("present");
    if (presenting_ == 1) state_.missed = state_.missNext > 0 ? state_.missed + 1 : 0;
    if (presenting_ == 1 && state_.missNext > 0) --state_.missNext;
    return presenting_ == 1 && state_.reaches;
  }
  void setVsync(bool on) override {
    vsync_ = on;
    owner(on ? "vsync on" : "vsync off");
  }
  bool vsync() const override { return state_.vsyncInUse.value_or(vsync_); }
  void setPaused(bool on) override {  // any thread
    state_.paused = on;
    state_.log(on ? "pause" : "unpause");
  }
  bool paused() const override { return state_.paused; }
  void waitForGpu() override {
    CHECK(state_.paused);
    CHECK_FALSE(busy());
    owner("wait");
  }
  void enterBackground() override {
    CHECK(state_.paused);
    CHECK_FALSE(busy());
    owner("background");
  }
  void enterForeground() override {
    CHECK_FALSE(busy());
    owner("foreground");
  }
  std::uint32_t missedFrames() override {
    CHECK(SDL_GetCurrentThreadID() == owner_);
    return presenting_ > 0 || state_.paused ? 0 : state_.missed;
  }
  std::uint32_t failures() override { return state_.failures; }
  bool frameSubmitted() override { return state_.submitted; }
  bool recreate() override {
    CHECK_FALSE(busy());
    const Depth inside(recreating_);
    owner("recreate");
    device_ = state_.failRecreates == 0;
    if (!device_) {
      --state_.failRecreates;
      return false;
    }
    for (const WindowId id : state_.recorded) CHECK(isWindow(state_.windows.at(id)));
    state_.recorded.clear();
    state_.failures = 0;
    return true;
  }
  std::string error() override { return "the fake's error"; }

private:
  struct Depth {
    int& n;
    explicit Depth(int& d) : n(d) { ++n; }
    ~Depth() { --n; }
    Depth(const Depth&) = delete;
    Depth& operator=(const Depth&) = delete;
  };
  // Inside a call that no lifecycle event may come into.
  bool busy() const { return rendering_ + presenting_ + recreating_ > 0; }

  struct Backend final : RendererBackend {
    explicit Backend(FakeAppRenderer& r) : renderer(r) {}
    void createTexture(TextureId, const TextureDesc&, std::span<const std::byte>) override {}
    void updateTexture(TextureId, int, int, int, int, std::span<const std::byte>) override {}
    void destroyTexture(TextureId) override {}
    void render(std::span<const FrameOutput>) override {
      const Depth inside(renderer.rendering_);
      ++renderer.state_.renders;
      renderer.owner("render");
    }
    std::size_t trimMemory() override {
      CHECK(renderer.rendering_ + renderer.presenting_ == 0);
      renderer.owner("trim");
      return renderer.state_.trimmed;
    }
    FakeAppRenderer& renderer;
  };

  static bool isWindow(SDL_Window* window) { return SDL_GetWindowID(window) != 0; }
  static std::string name(WindowId id) { return std::to_string(static_cast<std::uint32_t>(id)); }
  // Logs a call that only the owner thread may make.
  void owner(const std::string& call) const {
    CHECK(SDL_GetCurrentThreadID() == owner_);
    state_.log(call);
    if (state_.during) state_.during(call);
    if (!state_.throwIn.empty() && call.starts_with(state_.throwIn)) throw std::runtime_error(state_.throwIn);
  }

  FakeAppRendererState& state_;
  SDL_ThreadID owner_ = SDL_GetCurrentThreadID();
  Backend backend_{*this};
  bool opened_ = false;
  bool device_ = true;
  int rendering_ = 0, presenting_ = 0, recreating_ = 0;
  bool vsync_ = false;
};

// AppOptions::renderer's value for a FakeAppRenderer on `state`.
inline std::function<std::unique_ptr<wb::detail::AppRenderer>()> fakeAppRenderer(FakeAppRendererState& state) {
  return [&state] { return std::make_unique<FakeAppRenderer>(state); };
}

}  // namespace wb::sdl3::test
