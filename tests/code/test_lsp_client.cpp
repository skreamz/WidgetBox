// LspClient's lifecycle and failures over FakeTransport (an in-process FakeLspServer on its own
// thread), and stdioTransport over an in-memory ChildProcess. Every wait is counted or a hang guard
// (pumpUntil / waitUntil); timeouts and grace periods run on an injected clock.

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "fake_lsp_server.hpp"
#include "fake_transport.hpp"
#include "lsp_convert.hpp"
#include "lsp_fixture.hpp"
#include "lsp_rpc.hpp"
#include "test_support.hpp"
#include "widgetbox/code.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/widgets.hpp"

using wb::code::Json;
using wb::code::LspClient;
using wb::code::LspServerConfig;
using wb::code::LspState;
using wb::code::test::FakeLspServer;
using wb::code::test::FakeServerLink;
using wb::code::test::ConfigHook;
using wb::code::test::FakeTransport;
using wb::code::test::ManualClock;
using wb::code::test::pumpUntil;
using wb::code::test::waitUntil;

namespace {

FakeLspServer::Options mode(std::string m) {
    FakeLspServer::Options o;
    o.mode = std::move(m);
    return o;
}

Json obj(std::initializer_list<std::pair<std::string, Json>> members) {
    Json j = Json::object();
    for (const auto& [k, v] : members) j.set(k, v);
    return j;
}

Json note(std::string method, Json params) {
    return obj({{"jsonrpc", "2.0"}, {"method", std::move(method)}, {"params", std::move(params)}});
}

LspServerConfig fakeConfig() {
    LspServerConfig c;
    c.name = "fake";
    c.languageIds = {"lua"};
    return c;
}

// A client over a FakeTransport, recording its signals.
struct ClientHarness {
    wb::Context ctx;
    FakeServerLink server;
    std::shared_ptr<const std::atomic<bool>> terminated;
    std::shared_ptr<LspClient> client;
    std::vector<LspState> states;
    std::vector<std::pair<wb::code::LspMessageType, std::string>> shown, logs;

    explicit ClientHarness(FakeLspServer::Options o, LspServerConfig cfg = fakeConfig())
        : ClientHarness(std::make_unique<FakeTransport>(std::move(o)), std::move(cfg)) {}
    ClientHarness(std::unique_ptr<FakeTransport> t, LspServerConfig cfg)
        : server(t->link()), terminated(t->terminatedFlag()) {
        client = LspClient::start(ctx, std::move(t), std::move(cfg));
        client->onStateChanged([this](LspState s) { states.push_back(s); })
            .onMessageShown([this](wb::code::LspMessageType type, std::string_view text) {
                shown.emplace_back(type, std::string(text));
            })
            .onLogged([this](wb::code::LspMessageType type, std::string_view text) {
                logs.emplace_back(type, std::string(text));
            });
    }
    ~ClientHarness() { client.reset(); }

    std::vector<std::string> methods() const {
        return server.withServer([](const FakeLspServer& s) { return s.methods(); });
    }
    std::vector<Json> messages() const {
        return server.withServer([](const FakeLspServer& s) { return s.messages(); });
    }
    bool received(std::string_view method) const {
        const auto m = methods();
        return std::find(m.begin(), m.end(), method) != m.end();
    }
    bool running() { return pumpUntil(ctx, [&] { return client->state() == LspState::Running; }); }
};

// A launcher that records the spec and fails (or hands out a prepared child).
struct RecordingLauncher final : wb::ProcessLauncher {
    std::vector<wb::ProcessSpec> specs;
    std::unique_ptr<wb::ChildProcess> next;
    std::string error = "no such file";
    bool supported() const override { return true; }
    std::unique_ptr<wb::ChildProcess> start(const wb::ProcessSpec& spec, std::string* err) override {
        specs.push_back(spec);
        if (!next && err) *err = error;
        return std::move(next);
    }
};

// An in-memory child: scripted output, recorded input. Its script is shared with the test.
struct ChildScript {
    std::mutex m;
    std::string out, err, in;
    bool inputClosed = false;
    bool outEnded = false;
    std::vector<bool> kills;
    std::optional<int> code;
};

class FakeChildProcess final : public wb::ChildProcess {
public:
    explicit FakeChildProcess(std::shared_ptr<ChildScript> s) : s_(std::move(s)) {}
    wb::IoResult read(std::span<std::byte> out) override { return take(s_->out, out); }
    wb::IoResult readError(std::span<std::byte> out) override { return take(s_->err, out); }
    wb::IoResult write(std::span<const std::byte> in) override {
        std::lock_guard lock(s_->m);
        if (s_->inputClosed || s_->code) return {0, wb::IoStatus::Error};
        s_->in.append(reinterpret_cast<const char*>(in.data()), in.size());
        return {in.size(), wb::IoStatus::Ok};
    }
    void closeInput() override {
        std::lock_guard lock(s_->m);
        s_->inputClosed = true;
    }
    void kill(bool force) override {
        std::lock_guard lock(s_->m);
        s_->kills.push_back(force);
        if (force && !s_->code) s_->code = -9;
    }
    std::optional<int> exitCode() override {
        std::lock_guard lock(s_->m);
        return s_->code;
    }

private:
    wb::IoResult take(std::string& q, std::span<std::byte> out) {
        std::lock_guard lock(s_->m);
        const std::size_t n = std::min(out.size(), q.size());
        std::copy_n(reinterpret_cast<const std::byte*>(q.data()), n, out.data());
        q.erase(0, n);
        if (q.empty() && (s_->code || s_->outEnded)) return {n, wb::IoStatus::Closed};
        return {n, n > 0 ? wb::IoStatus::Ok : wb::IoStatus::NotReady};
    }
    std::shared_ptr<ChildScript> s_;
};

std::string readAll(wb::code::LspTransport& t) {
    std::string got;
    std::byte buf[4];
    for (;;) {
        const wb::IoResult r = t.read(buf);
        got.append(reinterpret_cast<const char*>(buf), r.bytes);
        if (r.status != wb::IoStatus::Ok) return got;
    }
}

}  // namespace

TEST_CASE("initialize negotiates capabilities and the position encoding") {
    FakeLspServer::Options o;
    o.encoding = "utf-8";
    ClientHarness h(o);
    CHECK(h.client->state() == LspState::Starting);
    CHECK(h.client->positionEncoding() == "utf-16");
    CHECK(h.client->name() == "fake");
    REQUIRE(h.running());
    CHECK(h.client->positionEncoding() == "utf-8");
    CHECK(h.client->serverCapabilities()["hoverProvider"].asBool());
    CHECK(h.states == std::vector<LspState>{LspState::Starting, LspState::Running});

    const auto sent = h.messages();
    REQUIRE(sent.size() >= 1);
    const Json& init = sent[0];
    CHECK(init["method"].asString() == "initialize");
    const Json& params = init["params"];
    CHECK(params.find("processId") != nullptr);
    CHECK(params["processId"].isNull());
    CHECK(params["clientInfo"]["name"].asString() == "WidgetBox");
    CHECK_FALSE(params["clientInfo"]["version"].asString().empty());
    CHECK(params.find("rootUri") != nullptr);
    CHECK(params["rootUri"].isNull());
    CHECK(params["rootPath"].isNull());
    CHECK(params["workspaceFolders"].isNull());
    const Json& caps = params["capabilities"];
    CHECK(caps["general"]["positionEncodings"] == Json(Json::Array{Json("utf-8"), Json("utf-16")}));
    CHECK(caps["textDocument"]["synchronization"]["dynamicRegistration"] == Json(false));
    CHECK(caps["textDocument"]["completion"]["completionItem"]["snippetSupport"].asBool());
    CHECK(caps["textDocument"]["completion"]["contextSupport"].asBool());
    CHECK(caps["textDocument"]["hover"]["contentFormat"] == Json(Json::Array{Json("plaintext"), Json("markdown")}));
    CHECK(caps["textDocument"]["signatureHelp"]["signatureInformation"]["parameterInformation"]["labelOffsetSupport"]
              .asBool());
    CHECK(caps["textDocument"]["definition"]["linkSupport"].asBool());
    CHECK(caps["textDocument"]["formatting"].type() == Json::Type::Object);
    CHECK(caps["textDocument"]["publishDiagnostics"]["versionSupport"].asBool());
    CHECK(caps["workspace"]["configuration"].asBool());
    CHECK(caps["workspace"]["workspaceFolders"].asBool());
    CHECK(caps["window"]["workDoneProgress"].asBool());

    // initialized follows the result.
    REQUIRE(waitUntil([&] { return h.received("initialized"); }));
    const auto methods = h.methods();
    CHECK(methods[0] == "initialize");
    CHECK(std::find(methods.begin(), methods.end(), "initialized") > methods.begin());

    using namespace wb::code;
    const unsigned f = h.client->features();
    CHECK((f & FeatureCompletion) != 0);
    CHECK((f & FeatureHover) != 0);
    CHECK((f & FeatureSignatureHelp) != 0);
    CHECK((f & FeatureDefinition) != 0);
    CHECK((f & FeatureDiagnostics) != 0);
    CHECK((f & FeatureFormatting) != 0);
    DocumentInfo lua{.uri = "file:///a.lua", .languageId = "lua"};
    DocumentInfo py{.uri = "file:///a.py", .languageId = "python"};
    CHECK(h.client->handles(lua));
    CHECK_FALSE(h.client->handles(py));
    CHECK(h.client->completionTriggers(lua) == ".");
    CHECK(h.client->signatureTriggers(lua) == "(,");
}

TEST_CASE("features are empty until Running") {
    ClientHarness h(mode("hang"));
    wb::code::DocumentInfo doc{.uri = "file:///a.lua", .languageId = "lua"};
    REQUIRE(waitUntil([&] { return h.received("initialize"); }));
    for (int i = 0; i < 5; ++i) h.ctx.update(0);
    CHECK(h.client->state() == LspState::Starting);
    CHECK(h.client->features() == 0);
    CHECK(h.client->completionTriggers(doc).empty());
    CHECK(h.client->signatureTriggers(doc).empty());
    CHECK(h.client->serverCapabilities().isNull());
    CHECK(h.states == std::vector<LspState>{LspState::Starting});

    // A normal server: still nothing before the update that delivers the answer.
    ClientHarness n(FakeLspServer::Options{});
    REQUIRE(waitUntil([&] { return n.client->stats().received >= 1; }));
    CHECK(n.client->features() == 0);
    REQUIRE(n.running());
    CHECK(n.client->features() != 0);
}

TEST_CASE("trigger characters are kept once each and capped") {
    // 5 000 distinct four-byte characters after ".", "::" and a repeated ".": "::" counts as ':',
    // repeats are dropped, and at most kMaxTriggerCharacters are kept (each found among at most
    // that many, so the list costs linear time).
    ClientHarness h(mode("hang"));
    REQUIRE(waitUntil([&] { return h.received("initialize"); }));
    Json triggers = Json(Json::Array{Json("."), Json("::"), Json(".")});
    for (std::uint32_t cp = 0x10000; cp < 0x10000 + 5000; ++cp) {
        std::string s;
        s += static_cast<char>(0xF0 | (cp >> 18));
        s += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        s += static_cast<char>(0x80 | (cp & 0x3F));
        triggers.push(std::move(s));
    }
    const Json caps = obj({{"completionProvider", obj({{"triggerCharacters", triggers}})},
                           {"signatureHelpProvider", obj({{"triggerCharacters", Json(Json::Array{Json("("), Json(",")})},
                                                          {"retriggerCharacters", Json(Json::Array{Json(","), Json(")")})}})}});
    h.server.sendFromServer(obj({{"jsonrpc", "2.0"}, {"id", 1}, {"result", obj({{"capabilities", caps}})}}));
    REQUIRE(h.running());
    wb::code::DocumentInfo doc{.uri = "file:///a.lua", .languageId = "lua"};
    const std::string completion = h.client->completionTriggers(doc);
    std::size_t codePoints = 0;
    for (const char c : completion) codePoints += (static_cast<unsigned char>(c) & 0xC0) != 0x80;
    CHECK(completion.starts_with(".:\xF0\x90\x80\x80"));
    CHECK(codePoints == wb::code::detail::kMaxTriggerCharacters);
    CHECK(h.client->signatureTriggers(doc) == "(,)");
}

TEST_CASE("a throwing stateChanged slot leaves no queued state behind") {
    // Starting and Stopping are queued for one posted job; the slot throws at Starting, and
    // Stopping is still emitted from the next update (not at the next state change).
    ManualClock clock;
    ConfigHook hook([&](wb::code::detail::RpcConfig& c) { c.now = clock.fn(); });
    ClientHarness h(mode("hang"));
    h.client->onStateChanged([](LspState s) {
        if (s == LspState::Starting) throw std::runtime_error("slot");
    });
    h.client->shutdown();
    CHECK_THROWS_AS(h.ctx.update(0), std::runtime_error);
    CHECK(h.states == std::vector<LspState>{LspState::Starting});
    h.ctx.update(0);
    CHECK(h.states == std::vector<LspState>{LspState::Starting, LspState::Stopping});
    CHECK(h.client->state() == LspState::Stopping);
}

TEST_CASE("a server exiting during initialize fails with its exit code and stderr") {
    ClientHarness h(mode("crash-on-initialize"));
    REQUIRE(pumpUntil(h.ctx, [&] { return h.client->state() == LspState::Failed; }));
    CHECK(h.client->failure().find("exited with code 3") != std::string::npos);
    CHECK(h.client->failure().find("boom") != std::string::npos);
    CHECK(h.client->errorOutput().find("boom") != std::string::npos);
    CHECK(h.client->features() == 0);
    REQUIRE(pumpUntil(h.ctx, [&] { return h.states.size() == 2; }));
    CHECK(h.states == std::vector<LspState>{LspState::Starting, LspState::Failed});
}

TEST_CASE("initialize timing out fails and kills the server") {
    ManualClock clock;
    ConfigHook hook([&](wb::code::detail::RpcConfig& c) { c.now = clock.fn(); });
    LspServerConfig cfg = fakeConfig();
    cfg.initializeTimeoutSeconds = 0.1;
    ClientHarness h(mode("hang"), cfg);
    REQUIRE(waitUntil([&] { return h.received("initialize"); }));
    for (int i = 0; i < 5; ++i) h.ctx.update(0);
    CHECK(h.client->state() == LspState::Starting);  // the clock has not moved
    clock.advance(0.2);
    REQUIRE(pumpUntil(h.ctx, [&] { return h.client->state() == LspState::Failed; }));
    CHECK(h.client->failure().find("initialize timed out") != std::string::npos);
    REQUIRE(waitUntil([&] { return h.terminated->load(); }));
    REQUIRE(pumpUntil(h.ctx, [&] { return h.states.size() == 2; }));
    CHECK(h.states == std::vector<LspState>{LspState::Starting, LspState::Failed});
}

TEST_CASE("shutdown goes Stopping then Stopped") {
    ManualClock clock;  // frozen: the server must exit by itself (no grace period runs out)
    ConfigHook hook([&](wb::code::detail::RpcConfig& c) { c.now = clock.fn(); });
    ClientHarness h(FakeLspServer::Options{});
    REQUIRE(h.running());
    h.states.clear();
    h.client->shutdown();
    CHECK(h.client->state() == LspState::Stopping);
    CHECK(h.states.empty());  // never from inside the call
    CHECK(h.client->features() == 0);
    h.client->shutdown();  // again: nothing
    h.ctx.update(0);
    REQUIRE(!h.states.empty());
    CHECK(h.states.front() == LspState::Stopping);
    REQUIRE(pumpUntil(h.ctx, [&] { return h.client->state() == LspState::Stopped; }));
    REQUIRE(pumpUntil(h.ctx, [&] { return h.states.size() == 2; }));
    CHECK(h.states == std::vector<LspState>{LspState::Stopping, LspState::Stopped});
    CHECK(h.client->failure().empty());
    const auto methods = h.methods();
    const auto shutdownAt = std::find(methods.begin(), methods.end(), "shutdown");
    REQUIRE(shutdownAt != methods.end());
    CHECK(std::find(shutdownAt, methods.end(), "exit") != methods.end());
    CHECK(h.server.withServer([](const FakeLspServer& s) { return s.exitCode(); }) == 0);
}

TEST_CASE("the client: shutdown ignored is followed by exit and a kill") {
    ManualClock clock;
    ConfigHook hook([&](wb::code::detail::RpcConfig& c) { c.now = clock.fn(); });
    ClientHarness h(mode("ignore-shutdown"));
    REQUIRE(h.running());
    h.client->shutdown();
    REQUIRE(waitUntil([&] { return h.received("shutdown"); }));
    for (int i = 0; i < 5; ++i) h.ctx.update(0);
    CHECK(h.client->state() == LspState::Stopping);
    CHECK_FALSE(h.received("exit"));
    clock.advance(2.5);  // past the shutdown grace: exit and close input
    REQUIRE(waitUntil([&] { return h.received("exit"); }));
    CHECK(h.client->state() == LspState::Stopping);
    clock.advance(1.5);  // past the exit grace: the kill
    REQUIRE(pumpUntil(h.ctx, [&] { return h.client->state() == LspState::Stopped; }));
    CHECK(h.terminated->load());
    CHECK(h.client->failure().empty());
    REQUIRE(pumpUntil(h.ctx, [&] { return h.states.size() == 4; }));
    CHECK(h.states ==
          std::vector<LspState>{LspState::Starting, LspState::Running, LspState::Stopping, LspState::Stopped});
}

TEST_CASE("the launcher gets the root as working directory and stderr captured") {
    wb::Context ctx;
    RecordingLauncher launcher;
    LspServerConfig cfg;
    cfg.command = {"fake-server", "--stdio"};
    cfg.rootPath = "/tmp/wb-no-such-root";  // only a string: nothing is created or entered
    cfg.environment = {"WB_A=1", "WB_B=two"};
    auto client = LspClient::start(ctx, launcher, cfg);
    REQUIRE(launcher.specs.size() == 1);
    CHECK(launcher.specs[0].args == cfg.command);
    CHECK(launcher.specs[0].workingDirectory == cfg.rootPath);
    CHECK(launcher.specs[0].environment == cfg.environment);
    CHECK(launcher.specs[0].captureStderr);

    cfg.rootPath.clear();
    auto other = LspClient::start(ctx, launcher, cfg);
    REQUIRE(launcher.specs.size() == 2);
    CHECK(launcher.specs[1].workingDirectory.empty());
    CHECK(launcher.specs[1].captureStderr);
}

TEST_CASE("a launch failure returns a failed client") {
    wb::Context ctx;
    RecordingLauncher launcher;
    const std::uint64_t threads = wb::code::detail::ioThreadsStarted();
    auto client = LspClient::start(ctx, launcher, {.command = {"widgetbox-no-such-program"}});
    REQUIRE(client);
    CHECK(client->state() == LspState::Failed);
    CHECK(client->failure().find("could not start 'widgetbox-no-such-program'") != std::string::npos);
    CHECK(client->failure().find("no such file") != std::string::npos);
    CHECK(client->features() == 0);
    CHECK(client->errorOutput().empty());
    CHECK(client->name() == "widgetbox-no-such-program");
    CHECK(wb::code::detail::ioThreadsStarted() == threads);  // no thread was started
    std::vector<LspState> states;
    client->onStateChanged([&](LspState s) { states.push_back(s); });
    client->shutdown();  // nothing: Failed is final
    CHECK(client->state() == LspState::Failed);
    ctx.update(0);
    CHECK(states == std::vector<LspState>{LspState::Failed});
    ctx.update(0);
    CHECK(states.size() == 1);

    // No command at all, and a null transport, fail the same way.
    auto none = LspClient::start(ctx, launcher, {});
    CHECK(none->state() == LspState::Failed);
    CHECK(none->failure().find("could not start") != std::string::npos);
    auto nothing = LspClient::start(ctx, std::unique_ptr<wb::code::LspTransport>(), {});
    CHECK(nothing->state() == LspState::Failed);
    CHECK(nothing->failure() == "no transport");
    CHECK(wb::code::detail::ioThreadsStarted() == threads);
}

TEST_CASE("showMessage and logMessage reach the signals") {
    ClientHarness h(mode("hang"));
    h.server.sendFromServer(note("window/showMessage", obj({{"type", 1}, {"message", "an error"}})));
    h.server.sendFromServer(note("window/logMessage", obj({{"type", 3}, {"message", "some info"}})));
    h.server.sendFromServer(note("window/logMessage", obj({{"type", 4}, {"message", "a log line"}})));
    h.server.sendFromServer(obj({{"jsonrpc", "2.0"},
                                 {"id", 77},
                                 {"method", "window/showMessageRequest"},
                                 {"params", obj({{"type", 2}, {"message", "a question"}})}}));
    REQUIRE(pumpUntil(h.ctx, [&] { return h.shown.size() == 2 && h.logs.size() == 2; }));
    using Shown = std::pair<wb::code::LspMessageType, std::string>;
    CHECK(h.shown[0] == Shown{wb::code::LspMessageType::Error, "an error"});
    CHECK(h.shown[1] == Shown{wb::code::LspMessageType::Warning, "a question"});
    CHECK(h.logs[0] == Shown{wb::code::LspMessageType::Info, "some info"});
    CHECK(h.logs[1] == Shown{wb::code::LspMessageType::Log, "a log line"});
}

TEST_CASE("a message type outside LSP's range, or none, is Log, and 5 is Debug") {
    ClientHarness h(mode("hang"));
    h.server.sendFromServer(note("window/logMessage", obj({{"type", 5}, {"message", "debug"}})));
    h.server.sendFromServer(note("window/logMessage", obj({{"type", 0}, {"message", "zero"}})));
    h.server.sendFromServer(note("window/logMessage", obj({{"type", 300}, {"message", "big"}})));
    h.server.sendFromServer(note("window/showMessage", obj({{"message", "untyped"}})));
    REQUIRE(pumpUntil(h.ctx, [&] { return h.shown.size() == 1 && h.logs.size() == 3; }));
    using Shown = std::pair<wb::code::LspMessageType, std::string>;
    CHECK(h.logs[0] == Shown{wb::code::LspMessageType::Debug, "debug"});
    CHECK(h.logs[1] == Shown{wb::code::LspMessageType::Log, "zero"});
    CHECK(h.logs[2] == Shown{wb::code::LspMessageType::Log, "big"});
    CHECK(h.shown[0] == Shown{wb::code::LspMessageType::Log, "untyped"});
}

TEST_CASE("destroying the client from its own stateChanged handler is safe") {
    wb::Context ctx;
    auto t = std::make_unique<FakeTransport>(mode("crash-on-initialize"));
    const auto terminated = t->terminatedFlag();
    std::shared_ptr<LspClient> client = LspClient::start(ctx, std::move(t), fakeConfig());
    std::weak_ptr<LspClient> weak = client;
    int calls = 0;
    client->onStateChanged([&](LspState s) {
        ++calls;
        if (s == LspState::Failed) client.reset();  // the last strong reference
    });
    REQUIRE(pumpUntil(ctx, [&] { return weak.expired(); }));
    CHECK(calls == 2);  // Starting, then Failed
    CHECK(terminated->load());
    for (int i = 0; i < 5; ++i) ctx.update(0);
    CHECK(calls == 2);
}

TEST_CASE("a client destroyed before its Context leaves nothing posted behind") {
    auto ctx = std::make_unique<wb::Context>();
    auto t = std::make_unique<FakeTransport>(mode("hang"));
    const FakeServerLink server = t->link();
    const auto terminated = t->terminatedFlag();
    auto client = LspClient::start(*ctx, std::move(t), fakeConfig());
    int states = 0, shown = 0, logs = 0;
    client->onStateChanged([&](LspState) { ++states; })
        .onMessageShown([&](wb::code::LspMessageType, std::string_view) { ++shown; })
        .onLogged([&](wb::code::LspMessageType, std::string_view) { ++logs; });
    for (int i = 0; i < 50; ++i) {
        server.sendFromServer(note("window/logMessage", obj({{"type", 4}, {"message", "x"}})));
        server.sendFromServer(note("window/showMessage", obj({{"type", 4}, {"message", "y"}})));
    }
    client->shutdown();  // a Stopping signal is posted too
    // Delivered to the inbox (and a drain job posted) with no update in between.
    REQUIRE(waitUntil([&] { return client->stats().received >= 100; }));
    client.reset();
    CHECK(terminated->load());
    const std::uint64_t drains = wb::code::detail::drainJobsRun();
    for (int i = 0; i < 5; ++i) ctx->update(0);
    CHECK(states == 0);
    CHECK(shown == 0);
    CHECK(logs == 0);
    CHECK(wb::code::detail::drainJobsRun() == drains);
    ctx.reset();
}

TEST_CASE("a client owned only by a CodeEditor is destroyed safely by ~Context") {
    wb::test::FakePlatform platform;
    auto ctx = std::make_unique<wb::Context>();
    ctx->setPlatform(&platform);
    wb::Window& win = ctx->createWindow({.size = {400, 300}});
    wb::TextEdit& te = win.root().add<wb::Column>().add<wb::TextEdit>();
    te.setText("local x = 1\n");
    auto editor = std::make_unique<wb::code::CodeEditor>(te, wb::code::CodeOptions{.uri = "file:///a.lua",
                                                                                   .languageId = "lua"});
    auto t = std::make_unique<FakeTransport>(mode("hang"));  // initialize stays in flight
    const FakeServerLink server = t->link();
    const auto terminated = t->terminatedFlag();
    auto client = LspClient::start(*ctx, std::move(t), fakeConfig());
    editor->addService(client);
    const std::weak_ptr<LspClient> weak = client;
    client.reset();
    ctx->update(0);
    REQUIRE(waitUntil([&] { return server.withServer([](const FakeLspServer& s) { return s.methods().size(); }) >= 1; }));
    server.sendFromServer(note("window/logMessage", obj({{"type", 4}, {"message", "queued"}})));
    REQUIRE(waitUntil([&] {
        const auto c = weak.lock();
        return c && c->stats().received >= 1;
    }));
    CHECK_FALSE(weak.expired());
    ctx.reset();  // the TextEdit goes in the window teardown: the editor releases the client
    CHECK(weak.expired());
    CHECK(terminated->load());
    editor.reset();  // inert by now
}

TEST_CASE("stdioTransport adapts a ChildProcess") {
    auto script = std::make_shared<ChildScript>();
    script->out = "Content-Length: 2\r\n\r\n{}";
    script->err = "warning: x\n";
    RecordingLauncher launcher;
    launcher.next = std::make_unique<FakeChildProcess>(script);
    wb::ProcessSpec spec;
    spec.args = {"server", "--stdio"};
    spec.workingDirectory = "/w";
    spec.captureStderr = true;
    std::string error;
    auto t = wb::code::stdioTransport(launcher, spec, &error);
    REQUIRE(t);
    CHECK(error.empty());
    REQUIRE(launcher.specs.size() == 1);
    CHECK(launcher.specs[0].args == spec.args);
    CHECK(launcher.specs[0].workingDirectory == "/w");

    CHECK(readAll(*t) == "Content-Length: 2\r\n\r\n{}");
    std::byte buf[64];
    const wb::IoResult e = t->readError(buf);
    CHECK(std::string(reinterpret_cast<const char*>(buf), e.bytes) == "warning: x\n");
    const std::string msg = "hello";
    const wb::IoResult w = t->write(std::as_bytes(std::span(msg.data(), msg.size())));
    CHECK(w.bytes == 5);
    CHECK(w.status == wb::IoStatus::Ok);
    CHECK(t->exitCode() == std::nullopt);
    t->closeInput();
    {
        std::lock_guard lock(script->m);
        CHECK(script->in == "hello");
        CHECK(script->inputClosed);
        CHECK(script->kills.empty());
    }
    t->terminate();
    CHECK(t->exitCode() == -9);
    t->terminate();  // idempotent
    {
        std::lock_guard lock(script->m);
        CHECK(script->kills == std::vector<bool>{true});
    }
    CHECK(t->read(buf).status == wb::IoStatus::Closed);

    // A child that already exited is reaped, not killed.
    auto done = std::make_shared<ChildScript>();
    done->code = 7;
    launcher.next = std::make_unique<FakeChildProcess>(done);
    auto t2 = wb::code::stdioTransport(launcher, spec);
    REQUIRE(t2);
    t2->terminate();
    CHECK(t2->exitCode() == 7);
    CHECK(done->kills.empty());

    // A launch failure: null, with the launcher's message.
    auto none = wb::code::stdioTransport(launcher, spec, &error);
    CHECK_FALSE(none);
    CHECK(error == "no such file");
}

TEST_CASE("after a failure the client detects itself nothing more reaches the host") {
    // initialize answered with an error, and the server goes on talking: the host sees
    // stateChanged(Failed) and then nothing from this server.
    ClientHarness h(mode("hang"));
    REQUIRE(waitUntil([&] { return h.received("initialize"); }));
    h.server.sendFromServer(obj({{"jsonrpc", "2.0"},
                                 {"id", 1},
                                 {"error", obj({{"code", -32603}, {"message", "no workspace"}})}}));
    h.server.sendFromServer(note("window/logMessage", obj({{"type", 3}, {"message", "after failure"}})));
    h.server.sendFromServer(note("window/showMessage", obj({{"type", 1}, {"message", "after failure too"}})));
    // All three are read before any update, so they reach the inbox together.
    REQUIRE(waitUntil([&] { return h.client->stats().received >= 3; }));
    REQUIRE(pumpUntil(h.ctx, [&] { return h.client->state() == LspState::Failed; }));
    CHECK(h.client->failure().find("initialize failed: no workspace") != std::string::npos);
    REQUIRE(waitUntil([&] { return h.terminated->load(); }));
    for (int i = 0; i < 10; ++i) h.ctx.update(0);
    CHECK(h.states == std::vector<LspState>{LspState::Starting, LspState::Failed});
    CHECK(h.logs.empty());
    CHECK(h.shown.empty());
}

TEST_CASE("shutdown while initializing waits for the initialize answer") {
    ManualClock clock;
    ConfigHook hook([&](wb::code::detail::RpcConfig& c) { c.now = clock.fn(); });
    ClientHarness h(mode("hang"));  // answers nothing by itself
    REQUIRE(waitUntil([&] { return h.received("initialize"); }));
    h.client->shutdown();
    CHECK(h.client->state() == LspState::Stopping);
    for (int i = 0; i < 10; ++i) h.ctx.update(0);
    CHECK(h.methods() == std::vector<std::string>{"initialize"});  // no shutdown yet
    // The answer comes: shutdown follows it, and initialized is never sent.
    h.server.sendFromServer(obj({{"jsonrpc", "2.0"}, {"id", 1}, {"result", obj({{"capabilities", Json::object()}})}}));
    REQUIRE(pumpUntil(h.ctx, [&] { return h.received("shutdown"); }));
    CHECK_FALSE(h.received("initialized"));
    CHECK(h.client->features() == 0);
    clock.advance(2.5);  // the hanging server never answers shutdown: exit, then the kill
    REQUIRE(waitUntil([&] { return h.received("exit"); }));
    clock.advance(1.5);
    REQUIRE(pumpUntil(h.ctx, [&] { return h.client->state() == LspState::Stopped; }));
    REQUIRE(pumpUntil(h.ctx, [&] { return h.states.size() == 3; }));
    CHECK(h.states == std::vector<LspState>{LspState::Starting, LspState::Stopping, LspState::Stopped});
}

TEST_CASE("shutdown while initializing gives up after the grace without an initialize deadline") {
    ManualClock clock;
    ConfigHook hook([&](wb::code::detail::RpcConfig& c) { c.now = clock.fn(); });
    LspServerConfig cfg = fakeConfig();
    cfg.initializeTimeoutSeconds = 0;  // no deadline
    ClientHarness h(mode("hang"), cfg);
    REQUIRE(waitUntil([&] { return h.received("initialize"); }));
    h.client->shutdown();
    for (int i = 0; i < 10; ++i) h.ctx.update(0);
    clock.advance(1.5);  // within the shutdown grace: still waiting
    for (int i = 0; i < 10; ++i) h.ctx.update(0);
    CHECK(h.client->state() == LspState::Stopping);
    CHECK_FALSE(h.terminated->load());
    clock.advance(1.0);  // past it: killed unanswered
    REQUIRE(pumpUntil(h.ctx, [&] { return h.client->state() == LspState::Stopped; }));
    CHECK(h.terminated->load());
    CHECK(h.client->failure().empty());
    CHECK_FALSE(h.received("shutdown"));  // never sent before initialize's answer (exit may be)
    REQUIRE(pumpUntil(h.ctx, [&] { return h.states.size() == 3; }));
    CHECK(h.states == std::vector<LspState>{LspState::Starting, LspState::Stopping, LspState::Stopped});
}

TEST_CASE("shutdown while initializing ends Failed when initialize times out") {
    ManualClock clock;
    ConfigHook hook([&](wb::code::detail::RpcConfig& c) { c.now = clock.fn(); });
    LspServerConfig cfg = fakeConfig();
    cfg.initializeTimeoutSeconds = 0.1;
    ClientHarness h(mode("hang"), cfg);
    REQUIRE(waitUntil([&] { return h.received("initialize"); }));
    h.client->shutdown();
    for (int i = 0; i < 5; ++i) h.ctx.update(0);
    CHECK(h.client->state() == LspState::Stopping);
    clock.advance(0.2);
    REQUIRE(pumpUntil(h.ctx, [&] { return h.client->state() == LspState::Failed; }));
    CHECK(h.client->failure().find("initialize timed out") != std::string::npos);
    REQUIRE(waitUntil([&] { return h.terminated->load(); }));
    CHECK_FALSE(h.received("shutdown"));
    REQUIRE(pumpUntil(h.ctx, [&] { return h.states.size() == 3; }));
    CHECK(h.states == std::vector<LspState>{LspState::Starting, LspState::Stopping, LspState::Failed});
}

// Decisions "Server presets": names, commands, language ids and settings only.
TEST_CASE("presets name the standard servers") {
    const std::string root = "/tmp/wb root";  // only a string: nothing is created there
    struct Expected {
        LspServerConfig config;
        std::string name;
        std::vector<std::string> command, languageIds;
    };
    const Expected expected[] = {
        {wb::code::clangdServer(root), "clangd", {"clangd"}, {"c", "cpp"}},
        {wb::code::pyrightServer(root), "pyright", {"pyright-langserver", "--stdio"}, {"python"}},
        {wb::code::luaLanguageServer(root), "lua-language-server", {"lua-language-server"}, {"lua"}},
        {wb::code::csharpLsServer(root), "csharp-ls", {"csharp-ls"}, {"csharp"}},
        {wb::code::omniSharpServer(root), "OmniSharp", {"OmniSharp", "-lsp"}, {"csharp"}},
    };
    const LspServerConfig defaults;
    for (const Expected& e : expected) {
        CAPTURE(e.name);
        CHECK(e.config.name == e.name);
        CHECK(e.config.command == e.command);
        CHECK(e.config.languageIds == e.languageIds);
        CHECK(e.config.rootPath == root);
        CHECK(e.config.environment.empty());
        CHECK(e.config.initializationOptions.isNull());
        CHECK(e.config.initializeTimeoutSeconds == defaults.initializeTimeoutSeconds);
        CHECK(e.config.requestTimeoutSeconds == defaults.requestTimeoutSeconds);
        CHECK(e.config.maxMessageBytes == defaults.maxMessageBytes);
        if (e.name == "pyright") {
            CHECK(e.config.settings ==
                  obj({{"python", obj({{"analysis", obj({{"autoSearchPaths", true}})}})}}));
            CHECK(e.config.settings.dump() == R"({"python":{"analysis":{"autoSearchPaths":true}}})");
        } else {
            CHECK(e.config.settings.isNull());
        }
    }
}

TEST_CASE("serversForLanguage lists the presets in the order to try them") {
    const std::string root = "/tmp/wb root";
    const auto names = [&](std::string_view languageId) {
        std::vector<std::string> out;
        for (const LspServerConfig& c : wb::code::serversForLanguage(languageId, root)) {
            CHECK(c.rootPath == root);
            CHECK(std::find(c.languageIds.begin(), c.languageIds.end(), languageId) != c.languageIds.end());
            out.push_back(c.name);
        }
        return out;
    };
    CHECK(names("c") == std::vector<std::string>{"clangd"});
    CHECK(names("cpp") == std::vector<std::string>{"clangd"});
    CHECK(names("python") == std::vector<std::string>{"pyright"});
    CHECK(names("lua") == std::vector<std::string>{"lua-language-server"});
    CHECK(names("csharp") == std::vector<std::string>{"csharp-ls", "OmniSharp"});
    const std::vector<LspServerConfig> csharp = wb::code::serversForLanguage("csharp", root);
    REQUIRE(csharp.size() == 2);
    CHECK(csharp[0].command == std::vector<std::string>{"csharp-ls"});
    CHECK(csharp[1].command == std::vector<std::string>{"OmniSharp", "-lsp"});
    CHECK(wb::code::serversForLanguage("ruby", root).empty());
    CHECK(wb::code::serversForLanguage("", root).empty());
}

TEST_CASE("a preset whose server is not installed fails to start") {
    wb::Context ctx;
    RecordingLauncher launcher;
    launcher.error = "not found";
    auto client = LspClient::start(ctx, launcher, wb::code::luaLanguageServer("/tmp/wb root"));
    REQUIRE(launcher.specs.size() == 1);
    CHECK(launcher.specs[0].args == std::vector<std::string>{"lua-language-server"});
    CHECK(launcher.specs[0].workingDirectory == "/tmp/wb root");
    CHECK(client->state() == LspState::Failed);
    CHECK(client->failure().find("could not start 'lua-language-server'") != std::string::npos);
    CHECK(client->name() == "lua-language-server");
    client.reset();
}
