// LspClient: the lifecycle (initialize, shutdown, failure) over one RpcConnection, and the
// LanguageService surface: completion, hover, signature help, definition and formatting (each
// answer converted in lsp_convert.cpp). Document sync and diagnostics live in lsp_sync.cpp
// (DocumentSync).
#include "widgetbox/code/lsp_client.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <map>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "lsp_convert.hpp"
#include "lsp_rpc.hpp"
#include "lsp_sync.hpp"
#include "widgetbox/code/uri.hpp"
#include "widgetbox/context.hpp"

#ifndef WB_CODE_VERSION
#define WB_CODE_VERSION "0"
#endif

namespace wb::code {

namespace detail {

std::function<void(RpcConfig&)>& lspClientConfigHook() {
    thread_local std::function<void(RpcConfig&)> hook;
    return hook;
}

}  // namespace detail

namespace {

using detail::RpcConfig;
using detail::RpcConnection;
using detail::RpcHandlers;
using detail::RpcResult;

Json strings(std::initializer_list<std::string_view> items) {
    Json a = Json::array();
    for (std::string_view s : items) a.push(s);
    return a;
}

Json object(std::initializer_list<std::pair<std::string_view, Json>> members) {
    Json o = Json::object();
    for (const auto& [k, v] : members) o.set(std::string(k), v);
    return o;
}

// The last path component (the workspace folder's name).
std::string baseName(std::string_view path) {
    while (path.size() > 1 && (path.back() == '/' || path.back() == '\\')) path.remove_suffix(1);
    const std::size_t slash = path.find_last_of("/\\");
    return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

// The last non-empty line of the server's stderr (at most kMaxLine bytes of it).
std::string lastLine(std::string_view text) {
    constexpr std::size_t kMaxLine = 300;
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) text.remove_suffix(1);
    const std::size_t nl = text.find_last_of('\n');
    std::string_view line = nl == std::string_view::npos ? text : text.substr(nl + 1);
    if (line.size() > kMaxLine) line = line.substr(line.size() - kMaxLine);
    return std::string(line);
}

// A capability given as true or as an options object.
bool offered(const Json& capability) {
    return capability.type() == Json::Type::Object || capability.asBool(false);
}

// The last code point of each trigger string ("::" as ":"), without repeats, until `out` holds
// kMaxTriggerCharacters: each is looked up among at most that many, so a list costs linear time.
void appendTriggers(std::string& out, const Json& list) {
    std::size_t count = 0;
    for (const char c : out) count += (static_cast<unsigned char>(c) & 0xC0) != 0x80;
    for (const Json& t : list.asArray()) {
        if (count >= detail::kMaxTriggerCharacters) return;
        const std::string_view s = t.asString();
        if (s.empty()) continue;
        std::size_t start = s.size() - 1;
        while (start > 0 && (static_cast<unsigned char>(s[start]) & 0xC0) == 0x80) --start;
        const std::string_view last = s.substr(start);
        if (out.find(last) == std::string::npos) {
            out += last;
            ++count;
        }
    }
}

Json clientCapabilities() {
    const Json formats = strings({"plaintext", "markdown"});
    return object({
        {"general", object({{"positionEncodings", strings({"utf-8", "utf-16"})}})},
        {"textDocument",
         object({
             {"synchronization", object({{"dynamicRegistration", false}})},
             {"completion", object({{"completionItem", object({{"snippetSupport", true}, {"documentationFormat", formats}})},
                                    {"contextSupport", true}})},
             {"hover", object({{"contentFormat", formats}})},
             {"signatureHelp",
              object({{"signatureInformation",
                       object({{"documentationFormat", formats},
                               {"parameterInformation", object({{"labelOffsetSupport", true}})},
                               {"activeParameterSupport", true}})}})},
             {"definition", object({{"linkSupport", true}})},
             {"formatting", Json::object()},
             {"publishDiagnostics", object({{"versionSupport", true}})},
         })},
        {"workspace", object({{"configuration", true}, {"workspaceFolders", true}})},
        {"window", object({{"workDoneProgress", true}})},
    });
}

// LSP's MessageType: 1..5 as they are; missing or anything else is Log.
LspMessageType messageType(const Json& type) {
    const std::int64_t t = type.asInt(4);
    return t >= 1 && t <= 5 ? static_cast<LspMessageType>(t) : LspMessageType::Log;
}

}  // namespace

struct LspClient::Impl {
    Impl(Context& c, LspServerConfig cfg) : ctx(c), config(std::move(cfg)), sync(c) {
        displayName = !config.name.empty()      ? config.name
                      : !config.command.empty() ? config.command.front()
                                                : std::string("language server");
    }

    Context& ctx;
    const LspServerConfig config;
    std::string displayName;
    LspState state = LspState::Starting;
    std::string failure;
    Json capabilities;  // null until Running
    std::string encoding = "utf-16";
    unsigned features = 0;
    std::string completionTriggers, signatureTriggers;
    int syncKind = 0;         // textDocumentSync: 0 none, 1 full, 2 incremental
    bool openClose = false;   // textDocumentSync.openClose
    std::unique_ptr<RpcConnection> conn;
    // The open documents (destroyed after conn is reset: it sends nothing then).
    detail::DocumentSync sync;
    // From the connection's configuration: whether initialize has a deadline, and the shutdown
    // grace (a shutdown() while initialize is pending waits that long when it has none).
    bool initializeDeadline = true;
    double shutdownGraceSeconds = RpcConnection::kShutdownGraceSeconds;
    // State changes whose stateChanged is still to be emitted, and whether a job will.
    std::deque<LspState> pendingStates;
    bool emitPosted = false;
    // UI-side counters (LspStats; the sync keeps stale and syncUnitsScanned; truncated adds the
    // additional edits cut here to the I/O thread's count).
    std::uint64_t itemsConverted = 0, truncated = 0;
    // The document whose last completion answer (in the current session) had items, and the
    // document and line whose last signature help answer showed something (isRetrigger): what
    // this client has on screen, as far as it can tell.
    std::weak_ptr<const DocumentInfo> completionShown;
    std::weak_ptr<const DocumentInfo> signatureShown;
    std::size_t signatureLine = 0;
    // Each request in flight: answers its Reply with an empty result (the client failed, stopped
    // or the request timed out, so a round shared with other services can end).
    std::map<std::int64_t, std::function<void()>> inFlight;
};

LspClient::LspClient(Token, Context& ctx, LspServerConfig config)
    : impl_(std::make_unique<Impl>(ctx, std::move(config))) {}

LspClient::~LspClient() {
    // Ends the I/O thread's posting and stops the server (bounded; see RpcConnection). Posted
    // jobs hold only weak references and do nothing afterwards.
    impl_->conn.reset();
}

// The client's own transitions and handlers, kept out of the header.
struct LspClient::Ops {
    // Records a state change. Its signal is emitted in the order of changes: at once from a
    // handler (a drain job), or from a posted job after a command (start, shutdown).
    static void setState(LspClient& c, Impl& m, LspState s, bool fromHandler) {
        m.state = s;
        m.pendingStates.push_back(s);
        if (fromHandler) {
            emitStates(c, m);
        } else if (!m.emitPosted) {
            postEmit(c, m);
        }
    }

    static void postEmit(LspClient& c, Impl& m) {
        m.emitPosted = true;
        m.ctx.post([w = c.weak_from_this()] {
            if (const std::shared_ptr<LspClient> self = w.lock()) {
                self->impl_->emitPosted = false;
                emitStates(*self, *self->impl_);
            }
        });
    }

    // The caller holds a strong reference: a slot may drop every other one.
    static void emitStates(LspClient& c, Impl& m) {
        // On unwind (a slot threw), the states still queued get a posted job of their own, so
        // they are emitted from the next update and not at the next change (as the drain does).
        struct Guard {
            LspClient& client;
            Impl& impl;
            ~Guard() {
                if (impl.pendingStates.empty() || impl.emitPosted) return;
                try {
                    postEmit(client, impl);
                } catch (...) {
                    // A throwing wake hook: the job is queued anyway (Context::post).
                }
            }
        } guard{c, m};
        while (!m.pendingStates.empty()) {
            const LspState s = m.pendingStates.front();
            m.pendingStates.pop_front();
            c.stateChanged.emit(s);
        }
    }

    static bool isFinal(LspState s) { return s == LspState::Stopped || s == LspState::Failed; }

    // Answers every request in flight with an empty result (each Reply at most once; a stale one,
    // as after its editor went, does nothing). The caller holds a strong reference: a Reply's
    // handler is host code and may drop every other one. The first exception propagates after
    // all were answered.
    static void answerInFlight(Impl& m, std::exception_ptr& error) {
        while (!m.inFlight.empty()) {
            const std::map<std::int64_t, std::function<void()>> pending = std::exchange(m.inFlight, {});
            for (const auto& [id, answer] : pending) {
                try {
                    answer();
                } catch (...) {
                    if (!error) error = std::current_exception();
                }
            }
        }
    }

    // Fails the client: the reason (plus the server's last stderr line), the server stopped.
    static void fail(LspClient& c, Impl& m, std::string reason, bool fromHandler = true) {
        if (isFinal(m.state)) return;
        if (m.conn) {
            const std::string line = lastLine(m.conn->errorOutput());
            if (!line.empty()) reason += "; stderr: " + line;
        }
        m.failure = std::move(reason);
        m.features = 0;
        // Nothing more reaches the host from this server: pending replies are dropped now, and
        // queued notifications and answers are not delivered. The server is stopped.
        if (m.conn) m.conn->abandon();
        m.sync.stop();
        finish(c, m, LspState::Failed, fromHandler);
    }

    // finalState, then the requests in flight answered empty (each runs whatever the other
    // throws; the first exception propagates).
    static void finish(LspClient& c, Impl& m, LspState s, bool fromHandler) {
        std::exception_ptr error;
        try {
            finalState(c, m, s, fromHandler);
        } catch (...) {
            error = std::current_exception();
        }
        answerInFlight(m, error);
        if (error) std::rethrow_exception(error);
    }

    // Enters Stopped or Failed: stateChanged, and the server's squiggles cleared whatever a host
    // handler throws from either (the first exception propagates after both ran).
    static void finalState(LspClient& c, Impl& m, LspState s, bool fromHandler) {
        std::exception_ptr error;
        try {
            setState(c, m, s, fromHandler);
        } catch (...) {
            error = std::current_exception();
        }
        try {
            m.sync.clearDiagnostics();
        } catch (...) {
            if (!error) error = std::current_exception();
        }
        if (error) std::rethrow_exception(error);
    }

    static void initialized(LspClient& c, Impl& m, RpcResult r) {
        if (m.state == LspState::Stopping) {
            // shutdown() came while initialize was pending: only now may shutdown be sent.
            m.conn->stopAfter(-1);  // the bound on the wait for this answer is no longer needed
            m.conn->stop(r.ok);     // a failed initialize: no shutdown, just exit and the kill
            return;
        }
        if (m.state != LspState::Starting) return;
        if (!r.ok) {
            std::string reason = "initialize failed";
            const std::string_view message = r.value["message"].asString();
            if (!message.empty()) reason += ": " + std::string(message);
            fail(c, m, std::move(reason));
            return;
        }
        const Json& caps = r.value["capabilities"];
        m.capabilities = caps.type() == Json::Type::Object ? caps : Json::object();
        const Json& cap = m.capabilities;
        m.encoding = cap["positionEncoding"].asString() == "utf-8" ? "utf-8" : "utf-16";
        const Json& sync = cap["textDocumentSync"];
        if (sync.type() == Json::Type::Object) {
            m.syncKind = static_cast<int>(sync["change"].asInt(0));
            m.openClose = sync["openClose"].asBool(false);
        } else {
            m.syncKind = static_cast<int>(sync.asInt(0));
            m.openClose = m.syncKind != 0;
        }
        unsigned f = FeatureDiagnostics;
        if (offered(cap["completionProvider"])) f |= FeatureCompletion;
        if (offered(cap["hoverProvider"])) f |= FeatureHover;
        if (offered(cap["signatureHelpProvider"])) f |= FeatureSignatureHelp;
        if (offered(cap["definitionProvider"])) f |= FeatureDefinition;
        if (offered(cap["documentFormattingProvider"])) f |= FeatureFormatting;
        m.features = f;
        m.completionTriggers.clear();
        appendTriggers(m.completionTriggers, cap["completionProvider"]["triggerCharacters"]);
        m.signatureTriggers.clear();
        appendTriggers(m.signatureTriggers, cap["signatureHelpProvider"]["triggerCharacters"]);
        appendTriggers(m.signatureTriggers, cap["signatureHelpProvider"]["retriggerCharacters"]);
        m.conn->notify("initialized", Json::object());
        // didOpen for the documents opened meanwhile.
        m.sync.start(*m.conn, m.syncKind, m.openClose, m.encoding == "utf-8",
                     m.config.maxMessageBytes != 0 ? m.config.maxMessageBytes : RpcConnection::kMaxMessageBytes);
        setState(c, m, LspState::Running, true);
    }

    static void notification(LspClient& c, std::string_view method, const Json& params) {
        Impl& m = *c.impl_;
        if (isFinal(m.state)) return;
        if (method == "textDocument/publishDiagnostics") {
            if (m.state == LspState::Running || m.state == LspState::Stopping) m.sync.publishDiagnostics(params);
        } else if (method == "window/showMessage") {
            c.messageShown.emit(messageType(params["type"]), params["message"].asString());
        } else if (method == "window/logMessage") {
            c.logged.emit(messageType(params["type"]), params["message"].asString());
        }
    }

    static void exited(LspClient& c, Impl& m, std::optional<int> code) {
        if (m.state == LspState::Stopping) {
            m.sync.stop();
            finish(c, m, LspState::Stopped, true);
            return;
        }
        fail(c, m, code ? "server exited with code " + std::to_string(*code) : std::string("server exited"));
    }

    static Json initializeParams(const LspServerConfig& config) {
        Json params = Json::object();
        params.set("processId", nullptr);
        params.set("clientInfo", object({{"name", "WidgetBox"}, {"version", WB_CODE_VERSION}}));
        if (config.rootPath.empty()) {
            params.set("rootPath", nullptr);
            params.set("rootUri", nullptr);
            params.set("workspaceFolders", nullptr);
        } else {
            const std::string uri = pathToUri(config.rootPath);
            params.set("rootPath", config.rootPath);
            params.set("rootUri", uri);
            params.set("workspaceFolders", Json(Json::Array{object({{"uri", uri}, {"name", baseName(config.rootPath)}})}));
        }
        if (!config.initializationOptions.isNull()) params.set("initializationOptions", config.initializationOptions);
        params.set("capabilities", clientCapabilities());
        return params;
    }

    // A feature request on `request`'s document (Decisions "Features"): the document's pending
    // changes are flushed first, then `method` is sent with `params` plus its textDocument. The
    // answer is converted (`convert`, UI thread) and delivered through `reply` only while the
    // client runs and the reply is not stale (nullopt from convert: nothing is delivered). An
    // error answer delivers an empty T, so the round can end and use another service's answer,
    // unless `showing` says this client's earlier answer is on screen for the document
    // (completion, signature help): then nothing is delivered, so the list or hint stays (servers
    // answer ContentModified or cancel on their own while the user types), and the request stays
    // in flight, so a later failure, stop or timeout still answers it empty.
    // The reply's on-stale callback cancels the request ($/cancelRequest), so every request 2f-1
    // makes stale is cancelled. A request the client cannot send (not running, the feature not
    // offered, a document waiting for its uri, the connection closed) is answered empty at
    // once, and one in flight when the client fails, stops or the request times out is answered
    // empty then (answerInFlight), so the editor never waits on the client.
    template <class T, class Convert>
    static void ask(LspClient& c, unsigned feature, const Request& request, const Reply<T>& reply,
                    const char* method, Json params, std::function<bool(const Impl&)> showing,
                    Convert convert) {
        Impl& m = *c.impl_;
        if (reply.stale()) return;
        if (m.state != LspState::Running || !(m.features & feature) || !m.conn || !request.doc ||
            !request.doc->document || !m.sync.prepareRequest(*request.doc)) {
            reply(T{});
            return;
        }
        params.set("textDocument", object({{"uri", request.doc->uri}}));
        const std::weak_ptr<LspClient> w = c.weak_from_this();
        const auto idCell = std::make_shared<std::int64_t>(0);  // set once request() returns
        const std::int64_t id = m.conn->request(
            method, std::move(params),
            [w, idCell, reply, show = std::move(showing), doc = request.doc, revision = request.revision,
             conv = std::move(convert)](RpcResult r) {
                const std::shared_ptr<LspClient> self = w.lock();
                if (!self) return;
                Impl& im = *self->impl_;
                im.inFlight.erase(*idCell);
                if (reply.stale()) return;
                // Not Running (shutdown() was called): the round ends with an empty answer.
                if (im.state != LspState::Running) return reply(T{});
                if (!r.ok) {
                    if (show && show(im)) {
                        im.inFlight[*idCell] = [reply] { reply(T{}); };  // still answered on failure
                        return;
                    }
                    return reply(T{});
                }
                std::optional<T> value = conv(im, doc, revision, r.value);
                if (value) reply(std::move(*value));
            });
        if (id == 0) {
            reply(T{});
            return;
        }
        *idCell = id;
        m.inFlight[id] = [reply] { reply(T{}); };
        reply.onStale([w, id] {
            if (const std::shared_ptr<LspClient> self = w.lock()) {
                self->impl_->inFlight.erase(id);
                if (self->impl_->conn) self->impl_->conn->cancel(id);
            }
        });
    }

    static Json positionParams(Impl& m, const Request& request) {
        Json params = Json::object();
        if (request.doc && request.doc->document)
            params.set("position", detail::toLspPosition(*request.doc->document, request.position, m.sync.utf8()));
        return params;
    }

    // A client that failed before any thread started; stateChanged(Failed) follows from a job.
    static std::shared_ptr<LspClient> failedClient(Context& ctx, LspServerConfig config, std::string reason) {
        auto c = std::make_shared<LspClient>(Token{}, ctx, std::move(config));
        c->impl_->failure = std::move(reason);
        setState(*c, *c->impl_, LspState::Failed, false);
        return c;
    }
};

std::shared_ptr<LspClient> LspClient::start(Context& ctx, ProcessLauncher& launcher, LspServerConfig config) {
    const std::string program = config.command.empty() ? std::string() : config.command.front();
    std::string error;
    std::unique_ptr<LspTransport> transport;
    if (config.command.empty()) {
        error = "no command";
    } else {
        ProcessSpec spec;
        spec.args = config.command;
        spec.workingDirectory = config.rootPath;
        spec.environment = config.environment;
        spec.captureStderr = true;
        transport = stdioTransport(launcher, spec, &error);
    }
    if (!transport) {
        return Ops::failedClient(ctx, std::move(config), "could not start '" + program + "': " +
                                                                   (error.empty() ? std::string("unknown error") : error));
    }
    return start(ctx, std::move(transport), std::move(config));
}

std::shared_ptr<LspClient> LspClient::start(Context& ctx, std::unique_ptr<LspTransport> transport,
                                            LspServerConfig config) {
    if (!transport) return Ops::failedClient(ctx, std::move(config), "no transport");
    auto c = std::make_shared<LspClient>(Token{}, ctx, std::move(config));
    Impl& m = *c->impl_;

    RpcConfig rc;
    rc.settings = m.config.settings;
    rc.rootUri = m.config.rootPath.empty() ? std::string() : pathToUri(m.config.rootPath);
    rc.maxMessageBytes = m.config.maxMessageBytes;
    rc.requestTimeoutSeconds = m.config.requestTimeoutSeconds;
    rc.initializeTimeoutSeconds = m.config.initializeTimeoutSeconds;
    if (const auto& hook = detail::lspClientConfigHook()) hook(rc);
    m.initializeDeadline = rc.initializeTimeoutSeconds > 0 && rc.initializeTimeoutSeconds <= 1e9;
    m.shutdownGraceSeconds = rc.shutdownGraceSeconds;

    // Every handler holds the client only weakly, and strongly while it runs (a signal handler
    // may drop the last other reference).
    const std::weak_ptr<LspClient> w = c;
    RpcHandlers h;
    h.notification = [w](std::string_view method, const Json& params) {
        if (const auto self = w.lock()) Ops::notification(*self, method, params);
    };
    h.failed = [w](std::string reason) {
        if (const auto self = w.lock()) Ops::fail(*self, *self->impl_, std::move(reason));
    };
    h.exited = [w](std::optional<int> code) {
        if (const auto self = w.lock()) Ops::exited(*self, *self->impl_, code);
    };
    h.timedOut = [w](std::int64_t id) {
        // The round the request belongs to ends with an empty answer.
        if (const auto self = w.lock()) {
            auto node = self->impl_->inFlight.extract(id);
            if (!node.empty()) node.mapped()();
        }
    };
    // stateChanged(Starting) comes first, from the next update (never from inside start).
    Ops::setState(*c, m, LspState::Starting, false);
    m.conn = std::make_unique<RpcConnection>(ctx, std::move(transport), std::move(rc), std::move(h));
    m.conn->request("initialize", Ops::initializeParams(m.config), [w](RpcResult r) {
        if (const auto self = w.lock()) Ops::initialized(*self, *self->impl_, std::move(r));
    });
    return c;
}

LspState LspClient::state() const { return impl_->state; }

const std::string& LspClient::failure() const { return impl_->failure; }

std::string LspClient::errorOutput() const { return impl_->conn ? impl_->conn->errorOutput() : std::string(); }

const Json& LspClient::serverCapabilities() const { return impl_->capabilities; }

std::string_view LspClient::positionEncoding() const { return impl_->encoding; }

void LspClient::shutdown() {
    Impl& m = *impl_;
    Context::DispatchGuard guard(m.ctx);
    if (m.state != LspState::Starting && m.state != LspState::Running) return;
    m.features = 0;
    m.sync.stop();  // nothing but shutdown and exit goes to the server now
    const bool initializing = m.state == LspState::Starting;
    Ops::setState(*this, m, LspState::Stopping, false);
    // The requests in flight are answered empty from the next update (never from inside this
    // command), so rounds shared with other services end.
    if (!m.inFlight.empty()) {
        m.ctx.post([w = weak_from_this()] {
            if (const std::shared_ptr<LspClient> self = w.lock()) {
                std::exception_ptr error;
                Ops::answerInFlight(*self->impl_, error);
                if (error) std::rethrow_exception(error);
            }
        });
    }
    // Nothing but initialize may go to the server before its answer: while it is pending,
    // shutdown waits for it (or for its timeout, which fails the client).
    if (m.conn && !initializing) m.conn->stop(true);
    // Without an initialize deadline that wait is bounded by the shutdown grace: then the
    // server is stopped (killed) unanswered.
    if (m.conn && initializing && !m.initializeDeadline) m.conn->stopAfter(m.shutdownGraceSeconds);
}

LspStats LspClient::stats() const {
    const Impl& m = *impl_;
    LspStats out;
    if (m.conn) {
        const detail::RpcStats r = m.conn->stats();
        out.sent = r.sent;
        out.received = r.received;
        out.malformed = r.malformed;
        out.dropped = r.dropped;
        out.coalesced = r.coalesced;
        out.truncated = r.truncated;
        out.cancelled = r.cancelled;
        out.lateAnswers = r.lateAnswers;
        out.unknownIds = r.unknownIds;
        out.drainJobs = r.drainJobs;
    }
    out.stale = m.sync.stale();
    out.itemsConverted = m.itemsConverted;
    out.truncated += m.truncated;
    out.syncUnitsScanned = m.sync.unitsScanned();
    return out;
}

LspClient& LspClient::onStateChanged(std::function<void(LspState)> fn) {
    stateChanged.connect(std::move(fn));
    return *this;
}

LspClient& LspClient::onMessageShown(std::function<void(LspMessageType, std::string_view)> fn) {
    messageShown.connect(std::move(fn));
    return *this;
}

LspClient& LspClient::onLogged(std::function<void(LspMessageType, std::string_view)> fn) {
    logged.connect(std::move(fn));
    return *this;
}

std::string_view LspClient::name() const { return impl_->displayName; }

unsigned LspClient::features() const { return impl_->state == LspState::Running ? impl_->features : 0; }

bool LspClient::handles(const DocumentInfo& doc) const {
    const auto& ids = impl_->config.languageIds;
    return ids.empty() || std::find(ids.begin(), ids.end(), doc.languageId) != ids.end();
}

void LspClient::open(const std::shared_ptr<const DocumentInfo>& doc, DiagnosticSink& sink) {
    impl_->sync.open(doc, sink);
}

void LspClient::close(const DocumentInfo& doc) { impl_->sync.close(doc); }

std::string LspClient::completionTriggers(const DocumentInfo&) const {
    return impl_->state == LspState::Running ? impl_->completionTriggers : std::string();
}

std::string LspClient::signatureTriggers(const DocumentInfo&) const {
    return impl_->state == LspState::Running ? impl_->signatureTriggers : std::string();
}

void LspClient::complete(const CompletionRequest& request, Reply<CompletionResult> reply) {
    Impl& m = *impl_;
    Json context = Json::object();
    context.set("triggerKind", request.trigger == TriggerKind::Character    ? 2
                               : request.trigger == TriggerKind::Incomplete ? 3
                                                                            : 1);
    if (request.trigger == TriggerKind::Character) context.set("triggerCharacter", request.triggerCharacter);
    Json params = Ops::positionParams(m, request);
    params.set("context", std::move(context));
    // A new session (not an incomplete answer's re-ask) shows nothing of ours yet.
    if (request.trigger != TriggerKind::Incomplete) m.completionShown.reset();
    std::function<bool(const Impl&)> showing;
    if (request.doc)
        showing = [doc = std::weak_ptr<const DocumentInfo>(request.doc)](const Impl& im) {
            const auto d = doc.lock();
            return d && im.completionShown.lock() == d;
        };
    Ops::ask(*this, FeatureCompletion, request, reply, "textDocument/completion", std::move(params),
             std::move(showing),
             [](Impl& im, const std::shared_ptr<const DocumentInfo>& doc, std::uint64_t revision,
                const Json& result) -> std::optional<CompletionResult> {
                 const TextDocument& d = *doc->document;
                 std::size_t cut = 0;
                 CompletionResult out = detail::toCompletion(d, result, im.sync.utf8(), d.revision() == revision,
                                                             CodeEditor::kMaxCompletionItems, &cut);
                 im.itemsConverted += out.items.size();
                 im.truncated += cut;
                 if (out.items.empty()) {
                     im.completionShown.reset();
                 } else {
                     im.completionShown = doc;
                 }
                 return out;
             });
}

void LspClient::hover(const Request& request, Reply<std::optional<HoverInfo>> reply) {
    Impl& m = *impl_;
    Ops::ask(*this, FeatureHover, request, reply, "textDocument/hover", Ops::positionParams(m, request), nullptr,
             [](Impl& im, const std::shared_ptr<const DocumentInfo>& doc, std::uint64_t revision,
                const Json& result) -> std::optional<std::optional<HoverInfo>> {
                 const TextDocument& d = *doc->document;
                 return detail::toHover(d, result, im.sync.utf8(), d.revision() == revision);
             });
}

void LspClient::signatureHelp(const Request& request, Reply<std::optional<SignatureHelpInfo>> reply) {
    Impl& m = *impl_;
    // 2f-1's Request carries no trigger: a server trigger character just before the position is
    // a TriggerCharacter; else, while the last answer for this document showed something on the
    // request's line, a ContentChange retrigger; else Invoked. A request on another line (the
    // hint closes when the caret leaves its line) or after an empty answer is not a retrigger.
    std::string trigger;
    if (request.doc && request.doc->document && request.position.column > 0) {
        const TextDocument& d = *request.doc->document;
        const TextPosition at = d.clamp(request.position);
        const std::string before = d.text({d.clamp({at.line, at.column >= 4 ? at.column - 4 : 0}), at});
        std::size_t start = before.size();
        while (start > 0) {
            --start;
            if ((static_cast<unsigned char>(before[start]) & 0xC0) != 0x80) break;
        }
        const std::string last = before.substr(start);
        if (!last.empty() && m.signatureTriggers.find(last) != std::string::npos) trigger = last;
    }
    const std::shared_ptr<const DocumentInfo> shown = m.signatureShown.lock();
    const bool retrigger = shown && shown == request.doc && m.signatureLine == request.position.line;
    Json context = Json::object();
    context.set("triggerKind", !trigger.empty() ? 2 : retrigger ? 3 : 1);
    if (!trigger.empty()) context.set("triggerCharacter", trigger);
    context.set("isRetrigger", retrigger);
    Json params = Ops::positionParams(m, request);
    params.set("context", std::move(context));
    std::function<bool(const Impl&)> showing;
    if (request.doc)
        showing = [doc = std::weak_ptr<const DocumentInfo>(request.doc), line = request.position.line](const Impl& im) {
            const auto d = doc.lock();
            return d && im.signatureShown.lock() == d && im.signatureLine == line;
        };
    Ops::ask(*this, FeatureSignatureHelp, request, reply, "textDocument/signatureHelp", std::move(params),
             std::move(showing),
             [line = request.position.line](Impl& im, const std::shared_ptr<const DocumentInfo>& doc, std::uint64_t,
                                            const Json& result) -> std::optional<std::optional<SignatureHelpInfo>> {
                 std::optional<SignatureHelpInfo> h = detail::toSignatureHelp(result);
                 if (h) {
                     im.signatureShown = doc;
                     im.signatureLine = line;
                 } else {
                     im.signatureShown.reset();
                 }
                 return h;
             });
}

void LspClient::definition(const Request& request, Reply<std::vector<Location>> reply) {
    Impl& m = *impl_;
    Ops::ask(*this, FeatureDefinition, request, reply, "textDocument/definition", Ops::positionParams(m, request),
             nullptr, [](Impl& im, const std::shared_ptr<const DocumentInfo>& doc, std::uint64_t,
                const Json& result) -> std::optional<std::vector<Location>> {
                 return detail::toLocations(*doc->document, doc->uri, result, im.sync.utf8());
             });
}

void LspClient::format(const Request& request, Reply<std::vector<TextReplace>> reply) {
    Json params = Json::object();
    if (request.doc)
        params.set("options", object({{"tabSize", request.doc->tabSize}, {"insertSpaces", request.doc->insertSpaces}}));
    Ops::ask(*this, FeatureFormatting, request, reply, "textDocument/formatting", std::move(params), nullptr,
             [](Impl& im, const std::shared_ptr<const DocumentInfo>& doc, std::uint64_t revision,
                const Json& result) -> std::optional<std::vector<TextReplace>> {
                 // Edits for an older text are dropped (the editor made the reply stale already).
                 if (doc->document->revision() != revision) return std::nullopt;
                 return detail::toEdits(*doc->document, result, im.sync.utf8());
             });
}

}  // namespace wb::code
