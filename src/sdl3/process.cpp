#include <widgetbox/sdl3.hpp>

#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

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

class SdlChildProcess final : public wb::ChildProcess {
public:
  explicit SdlChildProcess(SDL_Process* process) : process_(process) {}

  ~SdlChildProcess() override {
    if (!process_) return;
    if (!exited_) {
      SDL_KillProcess(process_, true);
      SDL_WaitProcess(process_, true, nullptr);
    }
    SDL_DestroyProcess(process_);  // closes the pipes it still owns
  }

  SdlChildProcess(const SdlChildProcess&) = delete;
  SdlChildProcess& operator=(const SdlChildProcess&) = delete;

  IoResult read(std::span<std::byte> out) override { return mapRead(SDL_GetProcessOutput(process_), out); }

  IoResult readError(std::span<std::byte> out) override {
    // Null (not captured) reads as an ended stream.
    auto* io = static_cast<SDL_IOStream*>(
        SDL_GetPointerProperty(SDL_GetProcessProperties(process_), SDL_PROP_PROCESS_STDERR_POINTER, nullptr));
    return mapRead(io, out);
  }

  IoResult write(std::span<const std::byte> in) override {
    SDL_IOStream* io = SDL_GetProcessInput(process_);  // null after closeInput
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
    SDL_IOStream* io = SDL_GetProcessInput(process_);
    if (!io) return;
    // SDL clears the process's input property when the stream closes (its cleanup hook), so
    // the later destroy does not close it twice.
    SDL_CloseIO(io);
  }

  void kill(bool force) override {
    if (exitCode()) return;
    SDL_KillProcess(process_, force);
  }

  std::optional<int> exitCode() override {
    if (exited_) return code_;
    int code = 0;
    if (!SDL_WaitProcess(process_, false, &code)) return std::nullopt;
    exited_ = true;
    code_ = code;
    return code_;
  }

private:
  SDL_Process* process_;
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
  SDL_Process* process = nullptr;
  {
    // SDL makes each pipe with pipe() and only then sets close-on-exec: two concurrent starts
    // could leak one child's pipe ends into the other (its input would never see end of file).
    static std::mutex creationMutex;
    const std::lock_guard<std::mutex> lock(creationMutex);
    process = SDL_CreateProcessWithProperties(props);
  }
  std::string message = process ? std::string() : std::string(SDL_GetError());
  SDL_DestroyProperties(props);
  if (!process) return fail(message.empty() ? std::string("could not start the process") : message);
  return std::make_unique<SdlChildProcess>(process);
#endif
}

}  // namespace wb::sdl3
