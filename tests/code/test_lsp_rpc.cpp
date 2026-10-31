// The JSON-RPC connection over an LspTransport, driven by FakeLspServer through FakeTransport. Every
// wait is counted or a hang guard (pumpUntil / waitUntil); nothing asserts elapsed time.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "fake_lsp_server.hpp"
#include "fake_transport.hpp"
#include "lsp_fixture.hpp"
#include "lsp_rpc.hpp"
#include "widgetbox/context.hpp"

using wb::code::Json;
using wb::code::detail::RpcConfig;
using wb::code::detail::RpcConnection;
using wb::code::detail::RpcHandlers;
using wb::code::detail::RpcResult;
using wb::code::test::FakeLspServer;
using wb::code::test::FakeServerLink;
using wb::code::test::FakeTransport;
using wb::code::test::pumpUntil;
using wb::code::test::waitUntil;

namespace {

constexpr std::size_t kUnlimited = std::numeric_limits<std::size_t>::max();

// An injected RpcConfig::now: time moves only when the test says so (shared, so it may outlive
// the connection on its I/O thread).
struct TestClock {
    std::shared_ptr<std::atomic<std::int64_t>> ns = std::make_shared<std::atomic<std::int64_t>>(0);
    std::function<std::chrono::steady_clock::time_point()> fn() const {
        return [n = ns] {
            return std::chrono::steady_clock::time_point(std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                std::chrono::nanoseconds(n->load())));
        };
    }
    void advance(double seconds) const { ns->fetch_add(static_cast<std::int64_t>(seconds * 1e9)); }
};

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

Json publish(std::string uri, std::int64_t version, std::size_t count) {
    Json diags = Json::array();
    for (std::size_t i = 0; i < count; ++i) {
        Json pos = obj({{"line", 0}, {"character", 0}});
        diags.push(obj({{"range", obj({{"start", pos}, {"end", pos}})}, {"message", "d"}}));
    }
    return note("textDocument/publishDiagnostics",
                obj({{"uri", std::move(uri)}, {"version", version}, {"diagnostics", std::move(diags)}}));
}

// A connection over a FakeTransport, recording what its handlers see.
struct Harness {
    wb::Context ctx;
    FakeServerLink server;
    std::shared_ptr<const std::atomic<bool>> terminated;
    std::vector<std::pair<std::string, Json>> notes;
    std::vector<std::pair<std::string, Json>> serverRequests;
    std::vector<std::string> failures;
    std::vector<std::optional<int>> exits;
    std::function<void(std::string_view, const Json&)> onNote;
    std::unique_ptr<RpcConnection> conn;

    explicit Harness(FakeLspServer::Options o, RpcConfig cfg = {}, std::size_t inputCapacity = kUnlimited)
        : Harness(std::make_unique<FakeTransport>(std::move(o), inputCapacity), std::move(cfg)) {}
    Harness(std::unique_ptr<FakeTransport> t, RpcConfig cfg) : server(t->link()), terminated(t->terminatedFlag()) {
        RpcHandlers h;
        h.notification = [this](std::string_view method, const Json& params) {
            notes.emplace_back(std::string(method), params);
            if (onNote) onNote(method, params);
        };
        h.serverRequest = [this](std::string_view method, const Json& params) {
            serverRequests.emplace_back(std::string(method), params);
        };
        h.failed = [this](std::string reason) { failures.push_back(std::move(reason)); };
        h.exited = [this](std::optional<int> code) { exits.push_back(code); };
        conn = std::make_unique<RpcConnection>(ctx, std::move(t), std::move(cfg), std::move(h));
    }
    ~Harness() { conn.reset(); }

    std::vector<std::string> methods() const {
        return server.withServer([](const FakeLspServer& s) { return s.methods(); });
    }
    bool received(std::string_view method) const {
        const auto m = methods();
        return std::find(m.begin(), m.end(), method) != m.end();
    }
    std::vector<Json> messages() const {
        return server.withServer([](const FakeLspServer& s) { return s.messages(); });
    }
    // The client's answer to the server's request `id`, once the server has it.
    std::optional<Json> answerTo(std::int64_t id) const {
        for (const Json& m : messages())
            if (m["method"].isNull() && m["id"].asInt(-1) == id) return m;
        return std::nullopt;
    }
    // Sends initialize and initialized with no update in between (the answer stays queued).
    void startServer() {
        conn->request("initialize", obj({{"processId", nullptr}}), [](RpcResult) {});
        conn->notify("initialized", Json::object());
    }
    std::size_t notesNamed(std::string_view method) const {
        return static_cast<std::size_t>(
            std::count_if(notes.begin(), notes.end(), [&](const auto& n) { return n.first == method; }));
    }
};

}  // namespace

TEST_CASE("a request is framed, answered and delivered on the UI thread") {
    Harness h(FakeLspServer::Options{});
    std::optional<RpcResult> got;
    std::thread::id where;
    const std::int64_t id = h.conn->request("initialize", obj({{"processId", nullptr}}), [&](RpcResult r) {
        got = std::move(r);
        where = std::this_thread::get_id();
    });
    CHECK(id == 1);
    // The fake parsed the frame and answered, and the I/O thread read the answer, with no update:
    // nothing is delivered until ctx.update.
    REQUIRE(waitUntil([&] { return h.conn->stats().received >= 1; }));
    CHECK_FALSE(got.has_value());
    const auto sent = h.messages();
    REQUIRE(sent.size() == 1);
    CHECK(sent[0]["jsonrpc"].asString() == "2.0");
    CHECK(sent[0]["id"].asInt() == 1);
    CHECK(sent[0]["method"].asString() == "initialize");
    CHECK(sent[0]["params"]["processId"].isNull());

    REQUIRE(pumpUntil(h.ctx, [&] { return got.has_value(); }));
    CHECK(where == std::this_thread::get_id());
    CHECK(got->ok);
    CHECK(got->value["serverInfo"]["name"].asString() == "fake");
    CHECK(h.conn->stats().sent == 1);
}

TEST_CASE("notifications arrive in order") {
    Harness h(mode("hang"));
    for (int i = 0; i < 5; ++i) h.server.sendFromServer(note("test/n", obj({{"i", i}})));
    REQUIRE(pumpUntil(h.ctx, [&] { return h.notes.size() == 5; }));
    for (int i = 0; i < 5; ++i) {
        CHECK(h.notes[static_cast<std::size_t>(i)].first == "test/n");
        CHECK(h.notes[static_cast<std::size_t>(i)].second["i"].asInt() == i);
    }
}

TEST_CASE("server requests are answered on the I/O thread") {
    RpcConfig cfg;
    cfg.settings = obj({{"python", obj({{"analysis", obj({{"autoSearchPaths", true}})}})}});
    Harness h(FakeLspServer::Options{}, cfg);
    h.startServer();  // the fake asks for workspace/configuration after initialized
    h.server.sendFromServer(obj({{"jsonrpc", "2.0"},
                                 {"id", 2001},
                                 {"method", "client/registerCapability"},
                                 {"params", obj({{"registrations", Json::array()}})}}));
    h.server.sendFromServer(obj({{"jsonrpc", "2.0"}, {"id", 2002}, {"method", "custom/unknown"}}));
    // No ctx.update anywhere: the I/O thread answers by itself.
    REQUIRE(waitUntil([&] {
        return h.answerTo(FakeLspServer::kConfigurationRequestId) && h.answerTo(2001) && h.answerTo(2002);
    }));
    const Json config = *h.answerTo(FakeLspServer::kConfigurationRequestId);
    CHECK(config["result"] == Json(Json::Array{obj({{"autoSearchPaths", true}})}));
    const Json reg = *h.answerTo(2001);
    REQUIRE(reg.find("result") != nullptr);
    CHECK(reg["result"].isNull());
    CHECK(reg.find("error") == nullptr);
    const Json unknown = *h.answerTo(2002);
    CHECK(unknown["error"]["code"].asInt() == -32601);
    CHECK(unknown.find("result") == nullptr);

    // The UI hears about them afterwards (the fake's own request and the scripted ones race).
    REQUIRE(pumpUntil(h.ctx, [&] { return h.serverRequests.size() == 3; }));
    std::vector<std::string> names;
    for (const auto& r : h.serverRequests) names.push_back(r.first);
    std::sort(names.begin(), names.end());
    CHECK(names == std::vector<std::string>{"client/registerCapability", "custom/unknown", "workspace/configuration"});
}

TEST_CASE("workspace configuration sections are looked up by dot path") {
    RpcConfig cfg;
    cfg.settings = obj({{"a", obj({{"b", 7}})}, {"c", true}});
    Harness h(mode("hang"), cfg);
    Json items = Json::array();
    items.push(obj({{"section", "a.b"}}));
    items.push(obj({{"section", "a.missing"}}));
    items.push(obj({{"section", ""}}));
    items.push(Json::object());
    items.push(obj({{"section", "c.d"}}));
    h.server.sendFromServer(obj({{"jsonrpc", "2.0"},
                                 {"id", "cfg"},
                                 {"method", "workspace/configuration"},
                                 {"params", obj({{"items", items}})}}));
    REQUIRE(waitUntil([&] { return h.messages().size() == 1; }));
    const Json answer = h.messages()[0];
    CHECK(answer["id"].asString() == "cfg");
    CHECK(answer["result"] == Json(Json::Array{Json(7), Json(), cfg.settings, cfg.settings, Json()}));
}

TEST_CASE("cancel sends cancelRequest and drops the late answer") {
    FakeLspServer::Options o;
    o.replyDelayMs = 60000;  // a hold: answered only by its cancel
    Harness h(o);
    bool ran = false;
    const std::int64_t id = h.conn->request("textDocument/hover", Json::object(), [&](RpcResult) { ran = true; });
    h.conn->cancel(id);  // no ctx.update in between
    REQUIRE(waitUntil([&] { return h.conn->stats().lateAnswers == 1; }));
    for (int i = 0; i < 5; ++i) h.ctx.update(0);
    CHECK_FALSE(ran);
    CHECK(h.conn->stats().cancelled == 1);
    CHECK(h.conn->stats().lateAnswers == 1);
    bool sawCancel = false;
    for (const Json& m : h.messages())
        if (m["method"].asString() == "$/cancelRequest") sawCancel = m["params"]["id"].asInt() == id;
    CHECK(sawCancel);
}

TEST_CASE("a response with an unknown id is dropped and counted") {
    Harness h(mode("hang"));
    bool ran = false;
    h.conn->request("textDocument/hover", Json::object(), [&](RpcResult) { ran = true; });
    h.server.sendFromServer(obj({{"jsonrpc", "2.0"}, {"id", 999}, {"result", nullptr}}));
    REQUIRE(waitUntil([&] { return h.conn->stats().unknownIds == 1; }));
    for (int i = 0; i < 5; ++i) h.ctx.update(0);
    CHECK_FALSE(ran);
    CHECK(h.conn->stats().lateAnswers == 0);
}

TEST_CASE("a request past its timeout is cancelled without a callback") {
    TestClock clock;
    RpcConfig cfg;
    cfg.requestTimeoutSeconds = 30;
    cfg.now = clock.fn();
    Harness h(mode("hang"), cfg);
    // Records the thread its destructor runs on: the callback (and what it captures) must die on
    // the UI thread.
    struct Probe {
        explicit Probe(std::atomic<std::thread::id>* o) : out(o) {}
        Probe(const Probe&) = delete;
        Probe& operator=(const Probe&) = delete;
        ~Probe() { out->store(std::this_thread::get_id()); }
        std::atomic<std::thread::id>* out;
    };
    std::atomic<std::thread::id> destroyedOn{};
    bool ran = false;
    auto probe = std::make_shared<Probe>(&destroyedOn);
    const std::int64_t id =
        h.conn->request("textDocument/hover", Json::object(), [p = std::move(probe), &ran](RpcResult) { ran = true; });
    REQUIRE(probe == nullptr);
    // The fake has the request, so the I/O thread registered its deadline: now pass it.
    REQUIRE(waitUntil([&] { return h.received("textDocument/hover"); }));
    CHECK(h.conn->stats().cancelled == 0);
    clock.advance(31);
    REQUIRE(pumpUntil(h.ctx, [&] { return destroyedOn.load() != std::thread::id{}; }));
    CHECK(destroyedOn.load() == std::this_thread::get_id());
    CHECK_FALSE(ran);
    REQUIRE(waitUntil([&] {
        for (const Json& m : h.messages())
            if (m["method"].asString() == "$/cancelRequest" && m["params"]["id"].asInt() == id) return true;
        return false;
    }));
}

TEST_CASE("a flood is coalesced and drained within the per-update budget") {
    FakeLspServer::Options o = mode("flood");
    o.floodCount = 20000;
    Harness h(o);
    // The fake floods the first document opened.
    const std::string uri = "file:///first.py";
    h.conn->openUri(uri);
    std::size_t perUpdate = 0;
    std::int64_t lastVersion = 0;
    std::size_t publishes = 0;
    h.onNote = [&](std::string_view method, const Json& params) {
        ++perUpdate;
        if (method == "textDocument/publishDiagnostics") {
            ++publishes;
            lastVersion = params["version"].asInt();
            CHECK(params["uri"].asString() == uri);
        }
    };
    h.conn->request("initialize", Json::object(), [&](RpcResult) { ++perUpdate; });
    h.conn->notify("textDocument/didOpen",
                   obj({{"textDocument", obj({{"uri", uri}, {"languageId", "python"}, {"version", 1}, {"text", "x"}})}}));
    h.conn->notify("initialized", Json::object());
    // Read the whole flood before draining anything: the inbox fills, logs are dropped past its
    // capacity, and publishes for the one uri coalesce.
    REQUIRE(waitUntil([&] { return h.conn->stats().received >= 1 + 20000 + 2000; }, 60));
    std::size_t maxPerUpdate = 0;
    REQUIRE(pumpUntil(h.ctx, [&] {
        maxPerUpdate = std::max(maxPerUpdate, std::exchange(perUpdate, 0));
        return h.notesNamed("window/logMessage") + h.conn->stats().dropped == 20000 && lastVersion == 2000;
    }, 60));
    const auto stats = h.conn->stats();
    CHECK(maxPerUpdate <= RpcConnection::kDrainMessagesPerUpdate);
    CHECK(maxPerUpdate > 0);
    CHECK(stats.coalesced > 0);
    CHECK(stats.dropped > 0);
    CHECK(publishes + stats.coalesced == 2000);
    CHECK(stats.inboxPeakMessages <= RpcConnection::kMaxInboxMessages + 1);
}

TEST_CASE("the fake floods only once a document is open") {
    // The fake itself (as widgetbox_fake_lsp runs it): `initialized` with nothing open writes no
    // flood; the first didOpen after it writes the whole flood for that uri.
    FakeLspServer::Options o = mode("flood");
    o.floodCount = 20;
    FakeLspServer server(o);
    const auto count = [](std::string_view out, std::string_view what) {
        std::size_t n = 0;
        for (std::size_t at = out.find(what); at != std::string_view::npos; at = out.find(what, at + 1)) ++n;
        return n;
    };
    const Json initialize = obj({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "initialize"}, {"params", Json::object()}});
    CHECK(count(server.receive(FakeLspServer::frame(initialize)), "\"capabilities\"") == 1);
    CHECK(server.receive(FakeLspServer::frame(obj({{"jsonrpc", "2.0"}, {"method", "initialized"}, {"params", Json::object()}}))).empty());
    const std::string uri = "file:///late.py";
    const Json open = obj({{"jsonrpc", "2.0"},
                           {"method", "textDocument/didOpen"},
                           {"params", obj({{"textDocument", obj({{"uri", uri}, {"languageId", "python"}, {"version", 1}, {"text", "x"}})}})}});
    const std::string out = server.receive(FakeLspServer::frame(open));
    CHECK(count(out, "window/logMessage") == 20);
    CHECK(count(out, "textDocument/publishDiagnostics") == 2);
    CHECK(count(out, uri) == 2);
    // Once only.
    const Json second = obj({{"jsonrpc", "2.0"},
                             {"method", "textDocument/didOpen"},
                             {"params", obj({{"textDocument", obj({{"uri", "file:///b.py"}, {"languageId", "python"}, {"version", 1}, {"text", "y"}})}})}});
    CHECK(server.receive(FakeLspServer::frame(second)).empty());
}

TEST_CASE("a throwing handler does not stall the drain") {
    Harness h(mode("hang"));
    std::vector<std::int64_t> seen;
    h.onNote = [&](std::string_view, const Json& params) {
        seen.push_back(params["i"].asInt());
        if (params["i"].asInt() == 0) throw std::runtime_error("handler");
    };
    for (int i = 0; i < 3; ++i) h.server.sendFromServer(note("test/n", obj({{"i", i}})));
    REQUIRE(waitUntil([&] { return h.conn->stats().received == 3; }));
    CHECK_THROWS_AS(h.ctx.update(0), std::runtime_error);
    CHECK(seen == std::vector<std::int64_t>{0});
    REQUIRE(pumpUntil(h.ctx, [&] { return seen.size() >= 3; }));
    for (int i = 0; i < 3; ++i) h.ctx.update(0);
    CHECK(seen == std::vector<std::int64_t>{0, 1, 2});
}

TEST_CASE("a wake hook that throws fails the connection, not the process") {
    Harness h(mode("hang"));
    h.ctx.setWakeHook([] { throw std::runtime_error("wake hook failed"); });
    h.server.sendFromServer(note("test/n", Json::object()));
    REQUIRE(waitUntil([&] { return h.conn->failed(); }));
    h.ctx.setWakeHook({});
    REQUIRE(pumpUntil(h.ctx, [&] { return !h.failures.empty(); }));
    CHECK(h.failures == std::vector<std::string>{"wake hook failed"});
    // The connection is over: a request goes nowhere.
    bool ran = false;
    CHECK(h.conn->request("textDocument/hover", Json::object(), [&](RpcResult) { ran = true; }) == 0);
    for (int i = 0; i < 3; ++i) h.ctx.update(0);
    CHECK_FALSE(ran);
}

TEST_CASE("the wake hook is called from the I/O thread") {
    Harness h(mode("hang"));
    auto calls = std::make_shared<std::atomic<int>>(0);
    auto caller = std::make_shared<std::atomic<std::thread::id>>();
    h.ctx.setWakeHook([calls, caller] {
        caller->store(std::this_thread::get_id());
        calls->fetch_add(1);
    });
    h.server.sendFromServer(note("test/n", Json::object()));
    REQUIRE(waitUntil([&] { return calls->load() > 0; }));
    CHECK(caller->load() != std::this_thread::get_id());
    REQUIRE(pumpUntil(h.ctx, [&] { return h.notes.size() == 1; }));
    h.ctx.setWakeHook({});
}

TEST_CASE("diagnostics for many uris stay bounded") {
    Harness h(mode("hang"));
    h.conn->openUri("file:///open/a.py");
    h.conn->openUri("file:///open/b.py");
    for (int i = 0; i < 30000; ++i) h.server.sendFromServer(publish("file:///other/" + std::to_string(i) + ".py", 1, 0));
    REQUIRE(waitUntil([&] { return h.conn->stats().received == 30000; }, 60));
    h.server.sendFromServer(publish("file:///open/a.py", 7, 1));
    REQUIRE(waitUntil([&] { return h.conn->stats().received == 30001; }));
    const auto stats = h.conn->stats();
    CHECK(stats.inboxPeakMessages <= RpcConnection::kMaxInboxMessages + 2);
    CHECK(stats.dropped >= 30000 - RpcConnection::kMaxInboxMessages);
    REQUIRE(pumpUntil(h.ctx, [&] {
        return std::any_of(h.notes.begin(), h.notes.end(),
                           [](const auto& n) { return n.second["uri"].asString() == "file:///open/a.py"; });
    }));
    CHECK(h.notes.back().second["version"].asInt() == 7);
    h.conn->closeUri("file:///open/a.py");
}

TEST_CASE("past the inbox capacity a publish for an open path written differently still queues") {
    Harness h(mode("hang"));
    h.conn->openUri("file:///C:/open/a.py");
    for (int i = 0; i < 12000; ++i) h.server.sendFromServer(publish("file:///other/" + std::to_string(i) + ".py", 1, 0));
    REQUIRE(waitUntil([&] { return h.conn->stats().received == 12000; }, 60));
    h.server.sendFromServer(publish("file:///c%3A/open/a.py", 7, 1));  // canonicalised by the server
    h.server.sendFromServer(publish("file:///c%3A/open/b.py", 8, 1));  // not open: dropped
    // received counts a message as it is framed, dropped once the inbox refused it.
    REQUIRE(waitUntil([&] {
        return h.conn->stats().dropped >= 12000 - RpcConnection::kMaxInboxMessages + 1;
    }));
    CHECK(h.conn->stats().received == 12002);
    REQUIRE(pumpUntil(h.ctx, [&] {
        return std::any_of(h.notes.begin(), h.notes.end(),
                           [](const auto& n) { return n.second["uri"].asString() == "file:///c%3A/open/a.py"; });
    }));
    CHECK(std::none_of(h.notes.begin(), h.notes.end(),
                       [](const auto& n) { return n.second["uri"].asString() == "file:///c%3A/open/b.py"; }));
    h.conn->closeUri("file:///C:/open/a.py");
}

TEST_CASE("a publish over the per-publish cap is truncated") {
    Harness h(mode("hang"));
    h.server.sendFromServer(publish("file:///a.py", 1, 15000));
    REQUIRE(pumpUntil(h.ctx, [&] { return h.notes.size() == 1; }));
    CHECK(h.notes[0].second["diagnostics"].size() == RpcConnection::kMaxDiagnosticsPerPublish);
    CHECK(h.notes[0].second["uri"].asString() == "file:///a.py");
    CHECK(h.notes[0].second["version"].asInt() == 1);
    CHECK(h.conn->stats().truncated == 5000);
}

TEST_CASE("a completion answer is truncated on the I/O thread") {
    Harness h(mode("hang"));
    Json items = Json::array();
    for (int i = 0; i < 5000; ++i) items.push(obj({{"label", "w" + std::to_string(i)}}));
    std::optional<RpcResult> list, array;
    const auto a = h.conn->request("textDocument/completion", Json::object(), [&](RpcResult r) { list = std::move(r); });
    const auto b = h.conn->request("textDocument/completion", Json::object(), [&](RpcResult r) { array = std::move(r); });
    h.server.sendFromServer(
        obj({{"jsonrpc", "2.0"}, {"id", a}, {"result", obj({{"isIncomplete", false}, {"items", items}})}}));
    h.server.sendFromServer(obj({{"jsonrpc", "2.0"}, {"id", b}, {"result", items}}));
    REQUIRE(pumpUntil(h.ctx, [&] { return list && array; }));
    CHECK(list->ok);
    CHECK(list->value["items"].size() == RpcConnection::kMaxCompletionItems + 1);
    CHECK(list->value["items"].size() == 2001);
    CHECK(list->value["isIncomplete"].asBool());
    CHECK(list->value["items"][2000]["label"].asString() == "w2000");
    // A bare array becomes a list, so isIncomplete can say it was cut.
    CHECK(array->value["items"].size() == 2001);
    CHECK(array->value["isIncomplete"].asBool());
    CHECK(h.conn->stats().truncated == 2 * (5000 - 2001));
}

TEST_CASE("a signature help answer is capped on the I/O thread") {
    Harness h(mode("hang"));
    Json params = Json::array();
    for (int i = 0; i < 300; ++i) params.push(obj({{"label", Json(Json::Array{Json(0), Json(1)})}}));
    Json sigs = Json::array();
    sigs.push(obj({{"label", "f(x)"}, {"parameters", params}}));
    for (int i = 1; i < 150; ++i) sigs.push(obj({{"label", "g" + std::to_string(i)}, {"parameters", params}}));
    std::optional<RpcResult> answer;
    const auto id = h.conn->request("textDocument/signatureHelp", Json::object(), [&](RpcResult r) { answer = std::move(r); });
    h.server.sendFromServer(obj({{"jsonrpc", "2.0"},
                                 {"id", id},
                                 {"result", obj({{"signatures", sigs}, {"activeSignature", 3}, {"activeParameter", 1}})}}));
    REQUIRE(pumpUntil(h.ctx, [&] { return answer.has_value(); }));
    CHECK(answer->ok);
    const Json& kept = answer->value["signatures"];
    REQUIRE(kept.size() == RpcConnection::kMaxSignatures);
    CHECK(kept[0]["label"].asString() == "f(x)");
    CHECK(kept[99]["label"].asString() == "g99");
    for (const Json& s : kept.asArray()) CHECK(s["parameters"].size() == RpcConnection::kMaxSignatureParameters);
    CHECK(answer->value["activeSignature"].asInt() == 3);
    CHECK(answer->value["activeParameter"].asInt() == 1);
    // 50 signatures, and 44 parameters of each signature kept.
    CHECK(h.conn->stats().truncated == 50 + 100 * (300 - RpcConnection::kMaxSignatureParameters));
}

TEST_CASE("the inbox is bounded by bytes as well as by messages") {
    // 100 notifications of 16 KiB with a 64 KiB message limit, read before any update: about
    // twice the limit queues, the rest are dropped; a response past the bound still queues.
    RpcConfig cfg;
    cfg.maxMessageBytes = std::size_t{64} << 10;
    Harness h(mode("hang"), cfg);
    const std::string text(std::size_t{16} << 10, 'x');
    std::optional<RpcResult> answer;
    const auto id = h.conn->request("textDocument/hover", Json::object(), [&](RpcResult r) { answer = std::move(r); });
    for (int i = 0; i < 100; ++i) h.server.sendFromServer(note("window/logMessage", obj({{"type", 4}, {"message", text}})));
    h.server.sendFromServer(obj({{"jsonrpc", "2.0"}, {"id", id}, {"result", obj({{"contents", text}})}}));
    REQUIRE(waitUntil([&] { return h.conn->stats().received == 101; }));
    const auto stats = h.conn->stats();
    const std::size_t queued = RpcConnection::maxInboxBytes(cfg.maxMessageBytes) / text.size() + 1;
    CHECK(stats.dropped >= 100 - queued);
    CHECK(stats.inboxPeakMessages <= queued + 1);
    REQUIRE(pumpUntil(h.ctx, [&] { return answer.has_value(); }));
    CHECK(answer->ok);
    CHECK(answer->value["contents"].asString().size() == text.size());
    CHECK(h.notesNamed("window/logMessage") + stats.dropped == 100);
    // Drained, the inbox has room again.
    h.server.sendFromServer(note("window/logMessage", obj({{"type", 4}, {"message", "after"}})));
    REQUIRE(pumpUntil(h.ctx, [&] { return h.notesNamed("window/logMessage") + stats.dropped == 101; }));
    CHECK(h.notes.back().second["message"].asString() == "after");
    CHECK(h.conn->stats().dropped == stats.dropped);
}

TEST_CASE("a malformed body is skipped and counted") {
    Harness h(mode("malformed-json"));
    std::optional<RpcResult> got;
    h.conn->request("textDocument/hover", Json::object(), [&](RpcResult r) { got = std::move(r); });
    REQUIRE(pumpUntil(h.ctx, [&] { return got.has_value(); }));
    CHECK(got->ok);
    CHECK(h.conn->stats().malformed == 1);
    CHECK_FALSE(h.conn->failed());
    CHECK(h.failures.empty());
}

TEST_CASE("a malformed header fails the connection") {
    Harness h(mode("malformed-header"));
    h.startServer();
    REQUIRE(pumpUntil(h.ctx, [&] { return !h.failures.empty(); }));
    CHECK(h.failures == std::vector<std::string>{"malformed message header"});
    CHECK(h.conn->failed());
    REQUIRE(waitUntil([&] { return h.terminated->load(); }));
}

TEST_CASE("an overflowing Content-Length fails the connection") {
    for (const char* value : {"99999999999999999999", "-5", "+5", "", "5x", "18446744073709551616"}) {
        CAPTURE(value);
        Harness h(mode("hang"));
        h.server.sendRawFromServer(std::string("Content-Length: ") + value + "\r\n\r\n{}");
        REQUIRE(pumpUntil(h.ctx, [&] { return !h.failures.empty(); }));
        CHECK(h.failures == std::vector<std::string>{"malformed message header"});
    }
}

TEST_CASE("header names are case-insensitive and other headers are ignored") {
    Harness h(mode("hang"));
    const std::string body = R"({"jsonrpc":"2.0","method":"test/n","params":{"i":1}})";
    h.server.sendRawFromServer("content-length:  " + std::to_string(body.size()) +
                               "\r\nContent-Type: application/vscode-jsonrpc; charset=utf-8\r\n\r\n" + body);
    REQUIRE(pumpUntil(h.ctx, [&] { return h.notes.size() == 1; }));
    CHECK(h.notes[0].second["i"].asInt() == 1);
    CHECK(h.failures.empty());
}

TEST_CASE("a header block past its limit fails the connection") {
    Harness h(mode("hang"));
    h.server.sendRawFromServer("X-Padding: " + std::string(RpcConnection::kMaxHeaderBytes, 'p'));
    REQUIRE(pumpUntil(h.ctx, [&] { return !h.failures.empty(); }));
    CHECK(h.failures == std::vector<std::string>{"malformed message header"});
}

TEST_CASE("an oversized message fails the connection") {
    RpcConfig cfg;
    cfg.maxMessageBytes = std::size_t{1} << 20;
    Harness h(mode("oversize"), cfg);
    h.startServer();
    REQUIRE(pumpUntil(h.ctx, [&] { return !h.failures.empty(); }));
    CHECK(h.failures == std::vector<std::string>{"message over 1048576 bytes"});
}

TEST_CASE("stderr is kept as a bounded tail") {
    Harness h(mode("stderr-flood"));
    h.startServer();
    const std::string flood = FakeLspServer::stderrFlood();
    const std::string tail = flood.substr(flood.size() - RpcConnection::kStderrKeepBytes);
    REQUIRE(waitUntil([&] { return h.conn->errorOutput() == tail; }));
    CHECK(h.conn->errorOutput().size() == 65536);
}

TEST_CASE("a server that stops reading never blocks the UI") {
    Harness h(mode("stop-reading"), RpcConfig{}, std::size_t{64} << 10);
    h.startServer();
    REQUIRE(waitUntil([&] { return h.received("initialized"); }));
    const Json big = obj({{"data", std::string(std::size_t{100} << 10, 'x')}});
    std::size_t before = h.conn->stats().outboxBytes;
    for (int i = 0; i < 100; ++i) {
        h.conn->notify("test/big", big);
        const std::size_t now = h.conn->stats().outboxBytes;
        CHECK(now > before);
        before = now;
        h.ctx.update(0);
    }
    CHECK_FALSE(h.conn->failed());
    CHECK(h.failures.empty());
}

TEST_CASE("an outbox past its cap fails the connection") {
    RpcConfig cfg;
    cfg.maxMessageBytes = std::size_t{1} << 20;
    Harness h(mode("stop-reading"), cfg, std::size_t{64} << 10);
    h.startServer();
    REQUIRE(waitUntil([&] { return h.received("initialized"); }));
    const std::string data(std::size_t{100} << 10, 'x');
    const Json big = obj({{"data", data}});
    const std::size_t oneMessage = big.dump().size() + 100;
    for (int i = 0; i < 30; ++i) h.conn->notify("test/big", big);
    REQUIRE(pumpUntil(h.ctx, [&] { return !h.failures.empty(); }));
    CHECK(h.failures == std::vector<std::string>{"server stopped reading its input"});
    CHECK(RpcConnection::maxOutboxBytes(cfg.maxMessageBytes) == std::size_t{2} << 20);
    CHECK(h.conn->stats().outboxPeakBytes <= (std::size_t{2} << 20) + oneMessage);
    CHECK(h.conn->stats().outboxPeakBytes > (std::size_t{2} << 20) - oneMessage);
}

TEST_CASE("graceful stop sends shutdown then exit") {
    // A frozen clock: no grace period can pass, so exit follows shutdown's answer and the server
    // exits by itself, however slow the machine.
    TestClock clock;
    RpcConfig cfg;
    cfg.now = clock.fn();
    Harness h(FakeLspServer::Options{}, cfg);
    h.startServer();
    h.conn->stop(true);
    REQUIRE(pumpUntil(h.ctx, [&] { return !h.exits.empty(); }));
    CHECK(h.exits == std::vector<std::optional<int>>{0});
    const auto m = h.methods();
    const auto shutdown = std::find(m.begin(), m.end(), "shutdown");
    REQUIRE(shutdown != m.end());
    CHECK(std::find(shutdown, m.end(), "exit") != m.end());
    CHECK(m.back() == "exit");
    CHECK(h.failures.empty());
    // Nothing goes out after a stop.
    CHECK(h.conn->request("textDocument/hover", Json::object(), [](RpcResult) {}) == 0);
}

TEST_CASE("shutdown ignored is followed by exit and a kill") {
    TestClock clock;
    RpcConfig cfg;
    cfg.now = clock.fn();  // the default graces (2 s, then 1 s), passed by hand
    Harness h(mode("ignore-shutdown"), cfg);
    h.startServer();
    h.conn->stop(true);
    REQUIRE(waitUntil([&] { return h.received("shutdown"); }));
    CHECK_FALSE(h.received("exit"));
    clock.advance(RpcConnection::kShutdownGraceSeconds + 1);
    REQUIRE(waitUntil([&] { return h.received("exit"); }));
    CHECK(h.exits.empty());
    clock.advance(RpcConnection::kExitGraceSeconds + 1);
    REQUIRE(pumpUntil(h.ctx, [&] { return !h.exits.empty(); }));
    CHECK(h.exits == std::vector<std::optional<int>>{FakeTransport::kKilledCode});
    const auto m = h.methods();
    const auto shutdown = std::find(m.begin(), m.end(), "shutdown");
    REQUIRE(shutdown != m.end());
    CHECK(std::find(shutdown, m.end(), "exit") != m.end());
    CHECK(h.terminated->load());
}

TEST_CASE("a server exiting by itself is reported with its code") {
    Harness h(FakeLspServer::Options{});
    h.server.sendFromServer(note("test/last", Json::object()));
    REQUIRE(waitUntil([&] { return h.conn->stats().received == 1; }));
    h.conn->notify("exit", Json());  // no shutdown first: the fake exits with 1
    REQUIRE(pumpUntil(h.ctx, [&] { return !h.exits.empty(); }));
    CHECK(h.notesNamed("test/last") == 1);
    CHECK(h.exits == std::vector<std::optional<int>>{1});
    CHECK(h.failures.empty());
}

TEST_CASE("destroying the connection mid-write returns and is race-free") {
    Harness h(FakeLspServer::Options{}, RpcConfig{}, std::size_t{64} << 10);
    const auto flag = h.terminated;
    h.conn->notify("test/huge", obj({{"data", std::string(std::size_t{50} << 20, 'x')}}));
    REQUIRE(waitUntil([&] { return h.conn->stats().outboxBytes < (std::size_t{50} << 20); }));
    h.conn.reset();
    CHECK(flag->load());
}

TEST_CASE("a drain job after destruction does nothing") {
    Harness h(mode("hang"));
    bool ran = false;
    h.conn->request("textDocument/hover", Json::object(), [&](RpcResult) { ran = true; });
    for (int i = 0; i < 3; ++i) h.server.sendFromServer(note("test/n", obj({{"i", i}})));
    h.server.sendFromServer(obj({{"jsonrpc", "2.0"}, {"id", 1}, {"result", nullptr}}));
    REQUIRE(waitUntil([&] { return h.conn->stats().received == 4; }));
    const std::uint64_t before = wb::code::detail::drainJobsRun();
    h.conn.reset();
    for (int i = 0; i < 3; ++i) h.ctx.update(0);
    CHECK(h.notes.empty());
    CHECK_FALSE(ran);
    CHECK(wb::code::detail::drainJobsRun() == before);
}

TEST_CASE("answers made on the I/O thread obey the outbox cap") {
    RpcConfig cfg;
    cfg.maxMessageBytes = std::size_t{64} << 10;  // the outbox cap is 128 KiB
    Harness h(mode("stop-reading"), cfg, std::size_t{64} << 10);
    h.startServer();
    REQUIRE(waitUntil([&] { return h.received("initialized"); }));
    // The server stopped reading but keeps asking: each answer is queued on the I/O thread.
    for (int i = 0; i < 5000; ++i)
        h.server.sendFromServer(obj({{"jsonrpc", "2.0"}, {"id", 10000 + i}, {"method", "custom/unknown"}}));
    REQUIRE(pumpUntil(h.ctx, [&] { return !h.failures.empty(); }, 60));
    CHECK(h.failures == std::vector<std::string>{"server stopped reading its input"});
    CHECK(h.conn->stats().outboxPeakBytes <= RpcConnection::maxOutboxBytes(cfg.maxMessageBytes));
}

TEST_CASE("a configuration answer past the outbox cap fails the connection") {
    RpcConfig cfg;
    cfg.maxMessageBytes = std::size_t{1} << 20;  // the outbox cap is 2 MiB
    cfg.settings = obj({{"big", std::string(std::size_t{50} << 10, 's')}});
    Harness h(mode("hang"), cfg);
    // 2000 items without a section each ask for all the settings: about 100 MB from 30 KB.
    Json items = Json::array();
    for (int i = 0; i < 2000; ++i) items.push(Json::object());
    h.server.sendFromServer(obj({{"jsonrpc", "2.0"},
                                 {"id", 1},
                                 {"method", "workspace/configuration"},
                                 {"params", obj({{"items", items}})}}));
    REQUIRE(pumpUntil(h.ctx, [&] { return !h.failures.empty(); }));
    CHECK(h.failures == std::vector<std::string>{"server stopped reading its input"});
    CHECK(h.conn->stats().outboxPeakBytes <= RpcConnection::maxOutboxBytes(cfg.maxMessageBytes));
}

TEST_CASE("a repeated Content-Length must agree") {
    {
        Harness h(mode("hang"));
        h.server.sendRawFromServer("Content-Length: 2\r\nContent-Length: 3\r\n\r\n{} ");
        REQUIRE(pumpUntil(h.ctx, [&] { return !h.failures.empty(); }));
        CHECK(h.failures == std::vector<std::string>{"malformed message header"});
    }
    {
        Harness h(mode("hang"));
        const std::string body = R"({"jsonrpc":"2.0","method":"test/n","params":{"i":2}})";
        const std::string length = std::to_string(body.size());
        h.server.sendRawFromServer("Content-Length: " + length + "\r\nContent-Length: " + length + "\r\n\r\n" + body);
        REQUIRE(pumpUntil(h.ctx, [&] { return h.notes.size() == 1; }));
        CHECK(h.notes[0].second["i"].asInt() == 2);
        CHECK(h.failures.empty());
    }
}

TEST_CASE("a null transport fails the connection through the failed handler") {
    wb::Context ctx;
    std::vector<std::string> failures;
    RpcHandlers handlers;
    handlers.failed = [&](std::string reason) { failures.push_back(std::move(reason)); };
    RpcConnection conn(ctx, nullptr, RpcConfig{}, std::move(handlers));
    CHECK(conn.failed());
    CHECK(conn.request("initialize", Json::object(), [](RpcResult) {}) == 0);
    REQUIRE(pumpUntil(ctx, [&] { return !failures.empty(); }));
    CHECK(failures == std::vector<std::string>{"no transport"});
}

namespace {

// A transport whose terminate() blocks until the test releases it (a child stuck in the kernel).
struct Gate {
    std::mutex m;
    std::condition_variable cv;
    bool released = false;
    std::atomic<bool> entered{false};
    std::atomic<bool> destroyed{false};
    void release() {
        {
            std::lock_guard lock(m);
            released = true;
        }
        cv.notify_all();
    }
};

class BlockingTransport final : public wb::code::LspTransport {
public:
    explicit BlockingTransport(std::shared_ptr<Gate> g) : g_(std::move(g)) {}
    ~BlockingTransport() override { g_->destroyed.store(true); }
    wb::IoResult read(std::span<std::byte>) override { return {0, wb::IoStatus::NotReady}; }
    wb::IoResult write(std::span<const std::byte> in) override { return {in.size(), wb::IoStatus::Ok}; }
    void closeInput() override {}
    void terminate() override {
        g_->entered.store(true);
        std::unique_lock lock(g_->m);
        g_->cv.wait(lock, [&] { return g_->released; });
    }
    std::optional<int> exitCode() override {
        std::lock_guard lock(g_->m);
        return g_->released ? std::optional<int>(0) : std::nullopt;
    }

private:
    std::shared_ptr<Gate> g_;
};

}  // namespace

TEST_CASE("the destructor returns while terminate blocks") {
    for (const bool graceful : {false, true}) {
        CAPTURE(graceful);
        auto gate = std::make_shared<Gate>();
        auto ctx = std::make_unique<wb::Context>();
        RpcConfig cfg;
        cfg.terminateWaitSeconds = 0.05;
        cfg.shutdownGraceSeconds = 0;  // exit at once, then terminate at once (inside the loop)
        cfg.exitGraceSeconds = 0;
        int handlerCalls = 0;
        RpcHandlers handlers;
        handlers.exited = [&](std::optional<int>) { ++handlerCalls; };
        handlers.failed = [&](std::string) { ++handlerCalls; };
        auto conn = std::make_unique<RpcConnection>(*ctx, std::make_unique<BlockingTransport>(gate), cfg,
                                                    std::move(handlers));
        conn->stop(graceful);
        REQUIRE(waitUntil([&] { return gate->entered.load(); }));
        conn.reset();  // returns although the loop is inside terminate()
        CHECK_FALSE(gate->destroyed.load());
        bool released = false;
        {
            std::lock_guard lock(gate->m);
            released = gate->released;
        }
        CHECK_FALSE(released);
        // The Context goes too; the detached thread never posts into it.
        ctx.reset();
        gate->release();
        REQUIRE(waitUntil([&] { return gate->destroyed.load(); }));
        CHECK(handlerCalls == 0);
    }
}

TEST_CASE("abandon drops every callback and delivers only the end") {
    FakeLspServer::Options o;
    o.replyDelayMs = 60000;  // a hold: never answered unless cancelled
    Harness h(o);
    bool ran = false;
    REQUIRE(h.conn->request("textDocument/hover", Json::object(), [&](RpcResult) { ran = true; }) != 0);
    h.server.sendFromServer(note("window/logMessage", obj({{"type", 3}, {"message", "queued"}})));
    REQUIRE(waitUntil([&] { return h.conn->stats().received >= 1; }));  // in the inbox, undelivered
    h.conn->abandon();
    h.conn->abandon();  // idempotent
    CHECK(h.conn->request("textDocument/hover", Json::object(), [&](RpcResult) { ran = true; }) == 0);
    REQUIRE(pumpUntil(h.ctx, [&] { return !h.exits.empty(); }));
    for (int i = 0; i < 5; ++i) h.ctx.update(0);
    CHECK_FALSE(ran);
    CHECK(h.notes.empty());
    CHECK(h.failures.empty());
    CHECK(h.exits.size() == 1);
    CHECK(h.terminated->load());
}
