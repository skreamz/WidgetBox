// LspClient over real child processes (wb::sdl3::ProcessLauncher). Every wait is a hang guard.

#include <atomic>
#include <cstddef>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "lsp_fixture.hpp"
#include "lsp_rpc.hpp"
#include "widgetbox/app.hpp"
#include "widgetbox/code.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/process.hpp"

using wb::code::LspClient;
using wb::code::LspState;
using wb::code::test::ConfigHook;
using wb::code::test::ManualClock;
using wb::code::test::pumpUntil;
using wb::code::test::waitUntil;

namespace {

// A child the kernel will not let go, around a real one: until the gate opens, its exit code is
// never reported and kill() blocks. Everything else goes to the real child.
struct Gate {
    std::mutex m;
    std::condition_variable cv;
    bool open = false;
    std::atomic<bool> killWaiting{false};
    std::atomic<std::size_t> written{0};
    std::atomic<bool> destroyed{false};
    void release() {
        {
            std::lock_guard lock(m);
            open = true;
        }
        cv.notify_all();
    }
    bool isOpen() {
        std::lock_guard lock(m);
        return open;
    }
};

class StuckChild final : public wb::ChildProcess {
public:
    StuckChild(std::unique_ptr<wb::ChildProcess> inner, std::shared_ptr<Gate> gate)
        : inner_(std::move(inner)), gate_(std::move(gate)) {}
    ~StuckChild() override {
        inner_.reset();  // the real child's teardown, after the App is gone
        gate_->destroyed = true;
    }
    wb::IoResult read(std::span<std::byte> out) override { return inner_->read(out); }
    wb::IoResult readError(std::span<std::byte> out) override { return inner_->readError(out); }
    wb::IoResult write(std::span<const std::byte> in) override {
        const wb::IoResult r = inner_->write(in);
        gate_->written += r.bytes;
        return r;
    }
    void closeInput() override { inner_->closeInput(); }
    void kill(bool force) override {
        gate_->killWaiting = true;
        std::unique_lock lock(gate_->m);
        gate_->cv.wait(lock, [&] { return gate_->open; });
        lock.unlock();
        inner_->kill(force);
    }
    std::optional<int> exitCode() override {
        if (!gate_->isOpen()) return std::nullopt;
        return inner_->exitCode();
    }
    void releaseThreadResources() override { inner_->releaseThreadResources(); }

private:
    std::unique_ptr<wb::ChildProcess> inner_;
    std::shared_ptr<Gate> gate_;
};

struct StuckLauncher final : wb::ProcessLauncher {
    wb::ProcessLauncher& real;
    std::shared_ptr<Gate> gate;
    StuckLauncher(wb::ProcessLauncher& r, std::shared_ptr<Gate> g) : real(r), gate(std::move(g)) {}
    bool supported() const override { return real.supported(); }
    std::unique_ptr<wb::ChildProcess> start(const wb::ProcessSpec& spec, std::string* error) override {
        auto child = real.start(spec, error);
        if (!child) return nullptr;
        return std::make_unique<StuckChild>(std::move(child), gate);
    }
};

}  // namespace

TEST_CASE("a client destroyed with a stuck child, then the App, tears down safely") {
    // The client's destructor gives up on the stuck child at once and detaches its I/O thread,
    // which then owns the transport. The App (and SDL) goes next; only then is the child let go,
    // so the real child's kill, reap and destruction run after SDL_Quit.
    const ConfigHook hook([](wb::code::detail::RpcConfig& c) { c.terminateWaitSeconds = 0.05; });
    auto gate = std::make_shared<Gate>();
    {
        wb::AppOptions options;
        options.headless = true;
        auto app = std::make_unique<wb::App>(options);
        StuckLauncher launcher(*app->processLauncher(), gate);
        wb::code::LspServerConfig cfg;
        cfg.command = {WB_TEST_CHILD, "--echo"};  // a live child that reads its input
        auto client = LspClient::start(app->context(), launcher, cfg);
        REQUIRE(client->state() == LspState::Starting);
        // initialize went down the real pipe.
        REQUIRE(waitUntil([&] { return gate->written.load() > 0; }));
        client.reset();  // terminate() blocks in kill(): the thread is detached
        REQUIRE(waitUntil([&] { return gate->killWaiting.load(); }));
        CHECK_FALSE(gate->destroyed.load());
        app.reset();  // SDL_Quit while the child is still alive and owned by the detached thread
    }
    gate->release();
    CHECK(waitUntil([&] { return gate->destroyed.load(); }));
}

// The I/O thread's SDL calls that can set an SDL error (a write to an exited child, the reap)
// leave nothing behind: the thread frees SDL's per-thread state as it ends. These two run in
// build-asan-sdl3 with LeakSanitizer on, and no suppression.
TEST_CASE("a server ignoring shutdown over a real pipe stops cleanly") {
    wb::AppOptions options;
    options.headless = true;
    wb::App app(options);
    ManualClock clock;
    wb::code::detail::RpcConfig cfg;
    cfg.now = clock.fn();
    wb::ProcessSpec spec;
    spec.args = {WB_TEST_CHILD, "--hang"};  // reads its input, answers nothing, never exits
    spec.captureStderr = true;
    std::string error;
    auto transport = wb::code::stdioTransport(*app.processLauncher(), spec, &error);
    REQUIRE(transport);
    std::vector<std::optional<int>> exits;
    wb::code::detail::RpcHandlers handlers;
    handlers.exited = [&](std::optional<int> code) { exits.push_back(code); };
    {
        wb::code::detail::RpcConnection conn(app.context(), std::move(transport), cfg, handlers);
        conn.notify("initialized", wb::code::Json::object());
        conn.stop(true);  // shutdown, never answered
        REQUIRE(waitUntil([&] { return conn.stats().outboxBytes == 0; }));
        clock.advance(2.5);  // exit and close the input
        REQUIRE(waitUntil([&] { return conn.stats().sent >= 3 && conn.stats().outboxBytes == 0; }));
        clock.advance(1.5);  // the kill
        REQUIRE(pumpUntil(app.context(), [&] { return !exits.empty(); }));
    }
    REQUIRE(exits.size() == 1);
    CHECK(exits[0].has_value());
}

TEST_CASE("a server crashing at start over a real pipe fails the client cleanly") {
    wb::AppOptions options;
    options.headless = true;
    wb::App app(options);
    wb::code::LspServerConfig cfg;
    cfg.command = {WB_TEST_CHILD, "--stderr", "5", "--exit", "3"};  // gone before or after initialize
    auto client = LspClient::start(app.context(), *app.processLauncher(), cfg);
    REQUIRE(pumpUntil(app.context(), [&] { return client->state() == LspState::Failed; }));
    CHECK(client->failure().find("exited with code 3") != std::string::npos);
    CHECK(client->failure().find("eeeee") != std::string::npos);
    client.reset();
}
