#include <widgetbox/sdl3.hpp>

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "app_detail.hpp"

namespace wb::sdl3 {

namespace {

struct EnvironmentDeleter {
  void operator()(SDL_Environment* env) const { SDL_DestroyEnvironment(env); }
};

// SDL's non-blocking pipe stream: bytes with the status SDL_GetIOStatus then reports.
IoResult mapRead(SDL_IOStream* io, std::span<std::byte> out) {
  if (!io) return {0, IoStatus::Closed};
  if (out.empty()) return {0, IoStatus::Ok};
  const std::size_t n = SDL_ReadIO(io, out.data(), out.size());
  switch (SDL_GetIOStatus(io)) {
    case SDL_IO_STATUS_EOF: return {n, IoStatus::Closed};
    case SDL_IO_STATUS_ERROR: return {n, IoStatus::Error};
    case SDL_IO_STATUS_NOT_READY: return {n, n > 0 ? IoStatus::Ok : IoStatus::NotReady};
    default: return {n, IoStatus::Ok};
  }
}

class SdlChildProcess;

// Every live SdlChildProcess, so quitWithChildProcesses can end their use of SDL before SDL_Quit.
// The mutex also serializes process creation (SDL makes each pipe with pipe() and only then sets
// close-on-exec: two concurrent starts could leak one child's pipe ends into the other, whose
// input would then never see end of file) and SDL_DestroyProcess against SDL_Quit. Never
// destroyed: a detached thread may still destroy a child while the process exits.
struct Registry {
  std::mutex m;
  std::unordered_set<SdlChildProcess*> live;
};

Registry& registry() {
  static Registry* const r = new Registry;
  return *r;
}

// The pipes are SDL_IOStreams found through the process's properties, which SDL_Quit destroys
// (leaking the streams, and racing with any thread that looks them up meanwhile). So each child
// takes its own mutex for every stream call, and before SDL_Quit the App closes the pipes of
// every child still alive (release()): from then on reads report Closed, writes Error, and only
// kill, the reap and SDL_DestroyProcess remain, none of which needs what SDL_Quit released.
class SdlChildProcess final : public wb::ChildProcess {
public:
  // Called with the registry mutex held.
  explicit SdlChildProcess(SDL_Process* process) : process_(process) { registry().live.insert(this); }

  ~SdlChildProcess() override { finish(); }

  SdlChildProcess(const SdlChildProcess&) = delete;
  SdlChildProcess& operator=(const SdlChildProcess&) = delete;

  IoResult read(std::span<std::byte> out) override {
    const std::lock_guard<std::mutex> lock(m_);
    if (released_ || !process_) return {0, IoStatus::Closed};
    return mapRead(SDL_GetProcessOutput(process_), out);
  }

  IoResult readError(std::span<std::byte> out) override {
    const std::lock_guard<std::mutex> lock(m_);
    if (released_ || !process_) return {0, IoStatus::Closed};
    return mapRead(errorStream(), out);
  }

  IoResult write(std::span<const std::byte> in) override {
    const std::lock_guard<std::mutex> lock(m_);
    // After closeInput no SDL call is made (SDL would set an error on this thread).
    if (released_ || inputClosed_ || !process_) return {0, IoStatus::Error};
    SDL_IOStream* io = SDL_GetProcessInput(process_);
    if (!io) return {0, IoStatus::Error};
    if (in.empty()) return {0, IoStatus::Ok};
    const std::size_t n = SDL_WriteIO(io, in.data(), in.size());
    if (n == in.size()) return {n, IoStatus::Ok};
    switch (SDL_GetIOStatus(io)) {
      case SDL_IO_STATUS_NOT_READY: return {n, n > 0 ? IoStatus::Ok : IoStatus::NotReady};
      case SDL_IO_STATUS_READY: return {n, n > 0 ? IoStatus::Ok : IoStatus::NotReady};
      default: return {n, IoStatus::Error};
    }
  }

  void closeInput() override {
    const std::lock_guard<std::mutex> lock(m_);
    if (released_ || inputClosed_ || !process_) return;
    inputClosed_ = true;
    closeStream(SDL_GetProcessInput(process_));
  }

  void kill(bool force) override {
    if (exitCode()) return;
    SDL_KillProcess(process_, force);
  }

  std::optional<int> exitCode() override {
    if (exited_ || !process_) return code_;
    int code = 0;
    if (!SDL_WaitProcess(process_, false, &code)) return std::nullopt;
    exited_ = true;
    code_ = code;
    return code_;
  }

  // Before SDL_Quit (registry mutex held): closes every pipe; later stream calls touch no SDL.
  void release() {
    const std::lock_guard<std::mutex> lock(m_);
    if (released_) return;
    released_ = true;
    if (!inputClosed_) closeStream(SDL_GetProcessInput(process_));
    inputClosed_ = true;
    closeStream(SDL_GetProcessOutput(process_));
    closeStream(errorStream());
  }

  // For a thread the caller owns, as its last use of this child: kill, reap and destroy now,
  // then free the SDL per-thread state (the error buffer) SDL keeps for this thread, which a
  // thread SDL did not create never frees otherwise. Not on the main thread while SDL is up,
  // whose SDL state belongs to the App. With SDL not initialized every thread counts as SDL's
  // main thread (none is recorded), so the state is freed then too. Under the registry lock, so
  // neither SDL_Init nor SDL_Quit changes what these read meanwhile.
  void releaseThreadResources() override {
    finish();
    const std::lock_guard<std::mutex> lock(registry().m);
    if (!SDL_IsMainThread() || SDL_WasInit(0) == 0) SDL_CleanupTLS();
  }

private:
  // The destructor's work, once: kill a running child (force), reap it, destroy the SDL process.
  void finish() {
    if (!process_) return;
    if (!exited_) {
      // Blocks only on the child (outside every lock): a child that cannot be reaped holds up
      // only this thread.
      SDL_KillProcess(process_, true);
      int code = 0;
      if (SDL_WaitProcess(process_, true, &code)) {
        exited_ = true;
        code_ = code;
      }
    }
    Registry& r = registry();
    const std::lock_guard<std::mutex> lock(r.m);  // never during SDL_Init or SDL_Quit
    r.live.erase(this);
    SDL_DestroyProcess(process_);  // closes the pipes it still owns (none once released)
    const std::lock_guard<std::mutex> own(m_);
    process_ = nullptr;
  }

  SDL_IOStream* errorStream() const {
    // Null (not captured) reads as an ended stream.
    return static_cast<SDL_IOStream*>(
        SDL_GetPointerProperty(SDL_GetProcessProperties(process_), SDL_PROP_PROCESS_STDERR_POINTER, nullptr));
  }

  static void closeStream(SDL_IOStream* io) {
    // SDL clears the process's property when its stream closes (a cleanup hook on the stream),
    // so SDL_DestroyProcess never closes it twice.
    if (io) SDL_CloseIO(io);
  }

  SDL_Process* process_;
  std::mutex m_;  // the streams, released_ and inputClosed_
  bool released_ = false;
  bool inputClosed_ = false;
  bool exited_ = false;
  int code_ = 0;
};

}  // namespace

bool ProcessLauncher::supported() const {
#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
  return false;
#else
  return true;
#endif
}

std::unique_ptr<wb::ChildProcess> ProcessLauncher::start(const wb::ProcessSpec& spec, std::string* error) {
  auto fail = [&](const std::string& message) -> std::unique_ptr<wb::ChildProcess> {
    if (error) *error = message;
    return nullptr;
  };
#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
  (void)spec;
  return fail("child processes are not available on this platform");
#else
  if (spec.args.empty() || spec.args.front().empty()) return fail("no program to start");

  std::vector<const char*> argv;
  argv.reserve(spec.args.size() + 1);
  for (const std::string& a : spec.args) argv.push_back(a.c_str());
  argv.push_back(nullptr);

  // SDL_CreateEnvironment(true) is a private copy of ours: entries added here never reach the
  // calling process.
  std::unique_ptr<SDL_Environment, EnvironmentDeleter> env(SDL_CreateEnvironment(true));
  if (!env) return fail(SDL_GetError());
  for (const std::string& entry : spec.environment) {
    const std::size_t eq = entry.find('=');
    if (eq == std::string::npos || eq == 0) continue;
    const std::string name = entry.substr(0, eq);
    if (!SDL_SetEnvironmentVariable(env.get(), name.c_str(), entry.c_str() + eq + 1, true)) {
      return fail(SDL_GetError());
    }
  }

  const SDL_PropertiesID props = SDL_CreateProperties();
  if (!props) return fail(SDL_GetError());
  SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv.data());
  SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, env.get());
  if (!spec.workingDirectory.empty()) {
    SDL_SetStringProperty(props, SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING, spec.workingDirectory.c_str());
  }
  SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);
  SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
  SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER,
                        spec.captureStderr ? SDL_PROCESS_STDIO_APP : SDL_PROCESS_STDIO_NULL);
  std::unique_ptr<wb::ChildProcess> child;
  std::string message;
  {
    // Serialized with every other start (close-on-exec, see Registry) and with SDL_Quit.
    Registry& r = registry();
    const std::lock_guard<std::mutex> lock(r.m);
    SDL_Process* process = SDL_CreateProcessWithProperties(props);
    if (process) {
      try {
        child = std::make_unique<SdlChildProcess>(process);
      } catch (...) {
        SDL_KillProcess(process, true);
        SDL_WaitProcess(process, true, nullptr);
        SDL_DestroyProcess(process);
        SDL_DestroyProperties(props);
        throw;
      }
    } else {
      message = SDL_GetError();
    }
  }
  SDL_DestroyProperties(props);
  if (!child) return fail(message.empty() ? std::string("could not start the process") : message);
  return child;
#endif
}

namespace detail {

void initWithChildProcesses(const std::function<void()>& init) {
  Registry& r = registry();
  const std::lock_guard<std::mutex> lock(r.m);
  init();
}

void quitWithChildProcesses(const std::function<void()>& quit) {
  Registry& r = registry();
  const std::lock_guard<std::mutex> lock(r.m);
  for (SdlChildProcess* child : r.live) child->release();
  quit();
}

}  // namespace detail

}  // namespace wb::sdl3
