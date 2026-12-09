// LspClient over real child processes (wb::sdl3::ProcessLauncher): widgetbox_fake_lsp (the
// FakeLspServer over stdio) behind a CodeEditor in a FakePlatform window, and widgetbox_test_child.
// Every wait is a hang guard; bounds are counted, timeouts run on a ManualClock.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "lsp_fixture.hpp"
#include "lsp_rpc.hpp"
#include "test_support.hpp"
#include "widgetbox/app.hpp"
#include "widgetbox/code.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/process.hpp"
#include "widgetbox/sdl3.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/widgets.hpp"

#include <SDL3/SDL.h>

using wb::Key;
using wb::TextPosition;
using wb::TextRange;
using wb::code::CodeEditor;
using wb::code::CodeOptions;
using wb::code::LspClient;
using wb::code::LspServerConfig;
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


// What became of a launched child, as the client's I/O thread saw it: its exit code once reported
// (the reap) and its destruction.
struct ChildWatch {
    std::atomic<bool> exited{false};
    std::atomic<int> exitCode{-1};
    std::atomic<bool> destroyed{false};
};

class WatchedChild final : public wb::ChildProcess {
public:
    WatchedChild(std::unique_ptr<wb::ChildProcess> inner, std::shared_ptr<ChildWatch> watch)
        : inner_(std::move(inner)), watch_(std::move(watch)) {}
    ~WatchedChild() override {
        inner_.reset();
        watch_->destroyed = true;
    }
    wb::IoResult read(std::span<std::byte> out) override { return inner_->read(out); }
    wb::IoResult readError(std::span<std::byte> out) override { return inner_->readError(out); }
    wb::IoResult write(std::span<const std::byte> in) override { return inner_->write(in); }
    void closeInput() override { inner_->closeInput(); }
    void kill(bool force) override { inner_->kill(force); }
    std::optional<int> exitCode() override {
        const std::optional<int> code = inner_->exitCode();
        if (code) {
            watch_->exitCode = *code;
            watch_->exited = true;
        }
        return code;
    }
    void releaseThreadResources() override { inner_->releaseThreadResources(); }

private:
    std::unique_ptr<wb::ChildProcess> inner_;
    std::shared_ptr<ChildWatch> watch_;
};

struct WatchLauncher final : wb::ProcessLauncher {
    wb::sdl3::ProcessLauncher real;
    std::shared_ptr<ChildWatch> watch = std::make_shared<ChildWatch>();
    bool supported() const override { return real.supported(); }
    std::unique_ptr<wb::ChildProcess> start(const wb::ProcessSpec& spec, std::string* error) override {
        auto child = real.start(spec, error);
        if (!child) return nullptr;
        return std::make_unique<WatchedChild>(std::move(child), watch);
    }
};

constexpr const char* kUri = "file:///fake/a.lua";

using Labels = std::vector<std::string>;

void collectLabels(const wb::Widget& w, std::vector<wb::Label*>& out) {
    for (const auto& c : w.children()) {
        if (auto* l = dynamic_cast<wb::Label*>(c.get())) out.push_back(l);
        collectLabels(*c, out);
    }
}

std::vector<std::string> shownTexts(const wb::Widget& w) {
    std::vector<wb::Label*> all;
    collectLabels(w, all);
    std::vector<std::string> out;
    for (wb::Label* l : all)
        if (l->visible()) out.push_back(l->text());
    return out;
}

wb::Popup* popupTagged(wb::Window& w, std::string_view tag) {
    for (const auto& c : w.overlay().children())
        if (auto* p = dynamic_cast<wb::Popup*>(c.get()); p && p->tag() == tag) return p;
    return nullptr;
}

// The fake's sanitizer reports go to files (WB_TEST_TMP_DIR/fake_lsp_san.<pid>), not into the
// client's errorOutput(): ctest's code-sdl3-fake-sanitizer-logs check (run after every code-sdl3
// case) fails and prints them. Our own options are kept, log_path is appended.
std::vector<std::string> sanitizerLogEnvironment() {
    std::vector<std::string> env;
    const std::string logPath = std::string("log_path=") + WB_TEST_TMP_DIR + "/fake_lsp_san";
    for (const char* name : {"ASAN_OPTIONS", "UBSAN_OPTIONS", "TSAN_OPTIONS"}) {
        const char* current = SDL_getenv(name);
        std::string value = current && *current ? std::string(current) + ":" + logPath : logPath;
        env.push_back(std::string(name) + "=" + value);
    }
    return env;
}

// A window with a TextEdit and a CodeEditor on kUri ("lua"), served by an LspClient started
// through the SDL ProcessLauncher on widgetbox_fake_lsp with `args`.
struct Session {
    WatchLauncher launcher;
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win;
    wb::TextEdit& te;
    std::unique_ptr<CodeEditor> editor;
    std::shared_ptr<LspClient> client;
    std::vector<LspState> states;

    Session(std::string_view text, std::vector<std::string> args, bool waitForRunning = true)
        : win(ctx.createWindow({.size = {600, 400}})), te(win.root().add<wb::Column>().add<wb::TextEdit>()) {
        ctx.setPlatform(&platform);
        te.setText(text);
        te.layout().stretch = 1;
        ctx.update(0);
        editor = std::make_unique<CodeEditor>(te, CodeOptions{.uri = kUri, .languageId = "lua"});
        LspServerConfig cfg;
        cfg.name = "fake";
        cfg.languageIds = {"lua"};
        cfg.command = {WB_FAKE_LSP};
        cfg.environment = sanitizerLogEnvironment();
        for (std::string& a : args) cfg.command.push_back(std::move(a));
        client = LspClient::start(ctx, launcher, std::move(cfg));
        client->onStateChanged([this](LspState st) { states.push_back(st); });
        editor->addService(client);
        if (waitForRunning) REQUIRE(pumpUntil(ctx, [&] { return client->state() == LspState::Running; }, 60));
    }
    ~Session() {
        editor.reset();
        client.reset();
    }
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    CodeEditor& ed() { return *editor; }
    ChildWatch& child() { return *launcher.watch; }

    void type(std::string str) {
        ctx.queueEvent(win.id(), wb::TextInputEvent{std::move(str)});
        ctx.update(0);
    }
    void key(Key k) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, {}});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, {}});
        ctx.update(0);
    }
    void caret(TextPosition p) {
        te.focus();
        te.setSelection({p, p});
        te.revealPosition(p);
        ctx.update(0);
    }
    void movePointer(TextPosition p) {
        const auto r = te.rectAt(p);
        REQUIRE(r);
        ctx.queueEvent(win.id(),
                       wb::PointerEvent{wb::PointerAction::Move, wb::PointerType::Mouse, r->center(), 0, 0, 0, {}});
        ctx.update(0);
    }
    bool until(const std::function<bool()>& done, double seconds = 60, double dt = 0) {
        return pumpUntil(ctx, done, seconds, dt);
    }
    // Advances the injected clock (half a second at a time) and pumps until done(): deadlines on
    // that clock pass in order, whatever the I/O thread was doing.
    bool advanceUntil(const ManualClock& clock, const std::function<bool()>& done) {
        for (int i = 0; i < 400; ++i) {
            if (done()) return true;
            clock.advance(0.5);
            pumpUntil(ctx, done, 0.05);
        }
        return done();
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

// ---- widgetbox_fake_lsp behind a CodeEditor -------------------------------------------------------

TEST_CASE("a real child process completes, hovers and publishes diagnostics") {
    Session s("bad\n\n", {});
    // The server's squiggle on `bad`, published after didOpen.
    REQUIRE(s.until([&] { return s.ed().diagnostics().size() == 1; }));
    CHECK(s.ed().diagnostics()[0].range == TextRange{{0, 0}, {0, 3}});
    CHECK(s.ed().diagnostics()[0].severity == wb::code::Severity::Warning);
    CHECK(s.ed().diagnostics()[0].message == "bad word");
    // Completion: `al` -> alpha.
    s.caret({1, 0});
    s.type("a");
    s.type("l");
    REQUIRE(s.until([&] { return s.ed().completionLabels() == Labels{"alpha", "alphabet"}; }));
    s.key(Key::Enter);
    CHECK(s.te.document().lineText(1) == "alpha");
    // Hover over it: the pointer rests (dt 0.02 lets the hover delay elapse, P6).
    s.movePointer({1, 2});
    REQUIRE(s.until([&] { return s.ed().hoverOpen(); }, 60, 0.02));
    wb::Popup* card = popupTagged(s.win, "code-hover");
    REQUIRE(card);
    CHECK(shownTexts(*card) == std::vector<std::string>{"alpha\nlocal alpha"});
    CHECK(s.client->state() == LspState::Running);
    s.client->shutdown();
    REQUIRE(s.until([&] { return s.client->state() == LspState::Stopped; }));
    CHECK(s.child().exited.load());
    CHECK(s.child().exitCode.load() == 0);
}

TEST_CASE("utf-8 negotiation works over stdio") {
    Session s("\n", {"--encoding", "utf-8"});
    CHECK(s.client->positionEncoding() == "utf-8");
    s.caret({0, 0});
    // U+1F600, a space, U+00E9, a space: 4 + 1 + 2 + 1 bytes before `bad`.
    s.type("\xF0\x9F\x98\x80 \xC3\xA9 bad");
    REQUIRE(s.te.document().lineText(0) == "\xF0\x9F\x98\x80 \xC3\xA9 bad");
    REQUIRE(s.until([&] { return s.ed().diagnostics().size() == 1; }));
    CHECK(s.ed().diagnostics()[0].range == TextRange{{0, 8}, {0, 11}});
    CHECK(s.ed().diagnostics()[0].severity == wb::code::Severity::Warning);
}

TEST_CASE("a crash, a hang and an ignored shutdown are survived") {
    SUBCASE("crash on completion") {
        Session s("\n", {"--mode", "crash-on-completion"});
        s.caret({0, 0});
        s.type("a");
        REQUIRE(s.until([&] { return s.client->state() == LspState::Failed; }));
        CHECK(s.client->failure().find("exited with code 4") != std::string::npos);
        CHECK(s.child().exitCode.load() == 4);
        // Typing goes on.
        s.type("b");
        CHECK(s.te.document().lineText(0) == "ab");
    }
    SUBCASE("crash on initialize") {
        Session s("\n", {"--mode", "crash-on-initialize"}, false);
        REQUIRE(s.until([&] { return s.client->state() == LspState::Failed; }));
        // The exit drain read stderr to its end before the client failed (P7).
        CHECK(s.client->failure().find("exited with code 3") != std::string::npos);
        CHECK(s.client->failure().find("boom") != std::string::npos);
        CHECK(s.states == std::vector<LspState>{LspState::Starting, LspState::Failed});
    }
    SUBCASE("hang") {
        ManualClock clock;
        const ConfigHook hook([&](wb::code::detail::RpcConfig& c) { c.now = clock.fn(); });
        Session s("\n", {"--mode", "hang"}, false);
        REQUIRE(s.advanceUntil(clock, [&] { return s.client->state() == LspState::Failed; }));
        CHECK(s.client->failure().find("initialize timed out") != std::string::npos);
        // The server was killed and reaped.
        REQUIRE(waitUntil([&] { return s.child().exited.load(); }, 60));
        CHECK(s.child().exitCode.load() != 0);
    }
    SUBCASE("ignored shutdown") {
        ManualClock clock;
        const ConfigHook hook([&](wb::code::detail::RpcConfig& c) { c.now = clock.fn(); });
        Session s("\n", {"--mode", "ignore-shutdown"});
        s.client->shutdown();
        REQUIRE(s.advanceUntil(clock, [&] { return s.client->state() == LspState::Stopped; }));
        CHECK(s.states.back() == LspState::Stopped);
        CHECK(std::find(s.states.begin(), s.states.end(), LspState::Failed) == s.states.end());
        REQUIRE(waitUntil([&] { return s.child().exited.load(); }, 60));
        // Killed by the client, not the fake's own orphan bound (exit code 7, after 60 s).
        CHECK(s.child().exitCode.load() != 7);
    }
}

TEST_CASE("a flood through a real pipe stays within the drain budget") {
    // 100 000 window/logMessage and 10 000 publishDiagnostics for the editor's document, written
    // when the document was opened (P15 RF1).
    constexpr std::size_t kFlood = 100000;
    // Not waiting for Running in the constructor: the counters must see every delivery.
    Session s("x\n", {"--mode", "flood", "--flood", std::to_string(kFlood)}, false);
    std::size_t logs = 0;
    std::size_t delivered = 0;  // logs and diagnostics changes in the current update
    s.client->onLogged([&](wb::code::LspMessageType, std::string_view) {
        ++logs;
        ++delivered;
    });
    s.ed().onDiagnosticsChanged([&] { ++delivered; });
    std::size_t maxPerUpdate = 0;
    std::size_t updatesWithMessages = 0;
    bool typed = false;
    const auto done = [&] { return logs + s.client->stats().dropped >= kFlood; };
    for (int i = 0; i < 200000 && !done(); ++i) {
        if (!typed && logs > 0) {
            // The app keeps taking input in the middle of the flood.
            // Both updates are counted: the caret's within the budget, the typed one within the
            // budget plus the one diagnostics change the edit itself may cause.
            constexpr std::size_t kBudget = wb::code::detail::RpcConnection::kDrainMessagesPerUpdate;
            s.caret({1, 0});
            CHECK(delivered <= kBudget);
            maxPerUpdate = std::max(maxPerUpdate, std::exchange(delivered, 0));
            s.type("y");
            CHECK(s.te.document().lineText(1) == "y");
            CHECK(delivered <= kBudget + 1);
            delivered = 0;
            typed = true;
            continue;
        }
        s.ctx.update(0);
        if (delivered > 0) ++updatesWithMessages;
        maxPerUpdate = std::max(maxPerUpdate, std::exchange(delivered, 0));
        if (!done()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    REQUIRE(done());
    CHECK(typed);
    const wb::code::LspStats st = s.client->stats();
    CHECK(logs + st.dropped == kFlood);
    CHECK(st.received >= kFlood + kFlood / 10);  // every message came through the pipe
    CHECK(maxPerUpdate > 0);
    CHECK(maxPerUpdate <= wb::code::detail::RpcConnection::kDrainMessagesPerUpdate);
    CHECK(updatesWithMessages > 1);
    CHECK(st.coalesced + st.stale + st.dropped > 0);
    CHECK(s.client->state() == LspState::Running);
    s.client->shutdown();
    REQUIRE(s.until([&] { return s.client->state() == LspState::Stopped; }));
}

TEST_CASE("stderr floods are bounded") {
    Session s("x\n", {"--mode", "stderr-flood"});
    REQUIRE(s.until([&] {
        return s.client->errorOutput().find("the last stderr line of the flood") != std::string::npos;
    }));
    CHECK(s.client->errorOutput().size() <= std::size_t{64} << 10);
    CHECK(s.client->state() == LspState::Running);
    s.client->shutdown();
    REQUIRE(s.until([&] { return s.client->state() == LspState::Stopped; }));
}

TEST_CASE("destroying the client with a live server returns and reaps it") {
    Session s("bad\n", {});
    REQUIRE(s.until([&] { return s.ed().diagnostics().size() == 1; }));
    CHECK_FALSE(s.child().exited.load());
    // The CodeEditor holds the client too: both go, and ~LspClient returns.
    s.editor.reset();
    s.client.reset();
    REQUIRE(waitUntil([&] { return s.child().destroyed.load(); }, 60));
    CHECK(s.child().exited.load());
}
