// The stdio transport: an LspTransport over a ChildProcess (the server's standard streams). It
// makes no OS call itself; the ChildProcess the launcher returns does.
//
// It owns the ChildProcess and nothing else, so it stays valid when it outlives the client, its
// Context, the launcher and the App (a client's I/O thread detached while terminate() waited on a
// child that cannot be reaped). The backend's ChildProcess has the same duty (see sdl3.hpp).
#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <utility>

#include "widgetbox/code/lsp_transport.hpp"

namespace wb::code {

namespace {

class StdioTransport final : public LspTransport {
public:
    explicit StdioTransport(std::unique_ptr<ChildProcess> child) : child_(std::move(child)) {}

    IoResult read(std::span<std::byte> out) override { return child_->read(out); }
    IoResult readError(std::span<std::byte> out) override { return child_->readError(out); }
    IoResult write(std::span<const std::byte> in) override { return child_->write(in); }
    void closeInput() override { child_->closeInput(); }

    // Kills the child (force) unless it has exited, then waits for its exit code. A child that is
    // never reaped keeps this waiting; the client stops waiting for its I/O thread after a bound.
    void terminate() override {
        if (exitCode()) return;
        child_->kill(true);
        for (int ms = 1; !exitCode(); ms = std::min(ms * 2, kMaxPollMs)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        }
    }

    void releaseThreadResources() override { child_->releaseThreadResources(); }

    std::optional<int> exitCode() override {
        if (!code_) code_ = child_->exitCode();
        return code_;
    }

private:
    static constexpr int kMaxPollMs = 16;
    std::unique_ptr<ChildProcess> child_;
    std::optional<int> code_;
};

}  // namespace

std::unique_ptr<LspTransport> stdioTransport(ProcessLauncher& launcher, const ProcessSpec& spec, std::string* error) {
    std::unique_ptr<ChildProcess> child = launcher.start(spec, error);
    if (!child) return nullptr;
    return std::make_unique<StdioTransport>(std::move(child));
}

}  // namespace wb::code
