#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace wb {

/// @addtogroup app
/// @{

/// The outcome class of one non-blocking read or write.
///   Ok       the call moved `bytes` bytes (possibly 0 for an empty buffer).
///   NotReady nothing could move right now (no output yet, or the input pipe is full): try later.
///   Closed   the stream ended (the child closed its output, or the input was closed).
///   Error    the stream failed (for a write: the child is gone).
enum class IoStatus : std::uint8_t { Ok, NotReady, Closed, Error };

/// An IoResult may carry bytes > 0 together with Closed or Error: consume the bytes first. On
/// read and write, Error counts as closed.
struct IoResult {
    std::size_t bytes = 0;
    IoStatus status = IoStatus::Ok;
};

/// What to launch. `args[0]` is the program, looked up on PATH by the implementation.
/// `environment` holds NAME=value entries added to the inherited environment (an entry without
/// '=' or with an empty name is ignored; the exact inherited set is the backend's, see its
/// header). Without `captureStderr` the child's stderr is discarded. An empty `workingDirectory`
/// inherits ours.
struct ProcessSpec {
    std::vector<std::string> args;
    std::string workingDirectory;
    std::vector<std::string> environment;
    bool captureStderr = false;
};

/// A running child process with piped standard streams. Every call is non-blocking. A
/// ChildProcess is used by one thread at a time. The destructor kills a running child (force)
/// and reaps it, and signals only that child, not its descendants. kill() is not a cross-thread
/// cancel: it must not run concurrently with any other call on the same object. The host must
/// not reap children it did not start (SIGCHLD ignored, waitpid(-1)), or exitCode() may never
/// report an exit.
class ChildProcess {
public:
    virtual ~ChildProcess() = default;
    /// The child's standard output.
    virtual IoResult read(std::span<std::byte> out) = 0;
    /// The child's standard error: Closed at once unless the spec asked to capture it.
    virtual IoResult readError(std::span<std::byte> out) = 0;
    /// The child's standard input. May write fewer bytes than offered (a full pipe) or return
    /// NotReady; a write to an exited child or after closeInput() is Error and never kills the
    /// calling process.
    virtual IoResult write(std::span<const std::byte> in) = 0;
    /// Closes the child's standard input (the child sees end of file). Idempotent.
    virtual void closeInput() = 0;
    /// Asks the child to stop (force: terminate at once). Does not wait.
    virtual void kill(bool force) = 0;
    /// The exit code once the child has exited, else nullopt. Reaps the child. The value for a
    /// child terminated by the system is backend-defined (a negative number on POSIX).
    virtual std::optional<int> exitCode() = 0;
    /// Ends this child's use of the calling thread, for a thread the caller created (never the
    /// main thread, nor one it does not own) that is about to finish. A backend may finish the
    /// child here (kill it if running, reap it, release it; its other calls then report the
    /// stream Closed or Error) and free per-thread state it keeps for that thread; the wb::sdl3
    /// backend does both. The default does nothing. A ChildProcess or LspTransport that wraps
    /// another must forward the call, or the wrapped backend's per-thread state is never freed.
    virtual void releaseThreadResources() {}
};

/// Starts child processes. Desktop backends launch; mobile ones report supported() == false.
class ProcessLauncher {
public:
    virtual ~ProcessLauncher() = default;
    virtual bool supported() const = 0;
    /// Null on failure, with a message in `*error` when given. May be called from any thread.
    virtual std::unique_ptr<ChildProcess> start(const ProcessSpec& spec, std::string* error = nullptr) = 0;
};

/// @}

}  // namespace wb
