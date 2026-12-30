#pragma once

#include <doctest/doctest.h>

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <vulkan/vulkan_core.h>  // before SDL_vulkan.h, which otherwise declares its own handles

#include <SDL3/SDL.h>

#include "widgetbox/app.hpp"
#include "widgetbox/app_vulkan.hpp"

// Defined in main.cpp, which also fails the run when any case leaves a validation message.
namespace wb::vulkan::test {

// Ends the process as skipped (77, or 1 with WB_REQUIRE_GPU) where no device presents to the
// offscreen driver's windows. Each case is a process of its own under ctest.
void needWindows();
[[noreturn]] void skip(const std::string& why);  // the same for another reason
bool hasWindows();

// The options with validation on, reporting to the log.
AppRendererOptions validated(AppRendererOptions r = {});
// `o` for an App on Vulkan, validated. Calls needWindows.
AppOptions onVulkan(AppOptions o = {}, AppRendererOptions r = {});

// Takes the messages so far out of the log: for a case that provokes one, or looks at them.
std::vector<std::string> takeMessages();

// An environment variable with another value (none: unset), for as long as it lives.
class Env {
 public:
  Env(const char* name, const char* value) : name_(name) {
    if (const char* old = SDL_getenv_unsafe(name)) old_ = old;
    set(value);
  }
  ~Env() { set(old_ ? old_->c_str() : nullptr); }
  Env(const Env&) = delete;
  Env& operator=(const Env&) = delete;

 private:
  void set(const char* value) const {
    if (value) SDL_setenv_unsafe(name_, value, 1);
    else SDL_unsetenv_unsafe(name_);
  }
  const char* name_;
  std::optional<std::string> old_;
};

// SDL's log at WARN and above while it lives. Any thread logs into SDL's lock-free handler, but the
// cases here log on their own.
class SdlLog {
 public:
  SdlLog() {
    SDL_GetLogOutputFunction(&old_, &oldData_);
    SDL_SetLogOutputFunction(&SdlLog::add, this);
  }
  ~SdlLog() { SDL_SetLogOutputFunction(old_, oldData_); }
  SdlLog(const SdlLog&) = delete;
  SdlLog& operator=(const SdlLog&) = delete;
  struct Line {
    int category;
    SDL_LogPriority priority;
    std::string text;
  };
  std::vector<Line> lines;

 private:
  static void SDLCALL add(void* self, int category, SDL_LogPriority priority, const char* text) {
    if (priority >= SDL_LOG_PRIORITY_WARN) static_cast<SdlLog*>(self)->lines.push_back({category, priority, text});
  }
  SDL_LogOutputFunction old_ = nullptr;
  void* oldData_ = nullptr;
};

}  // namespace wb::vulkan::test
