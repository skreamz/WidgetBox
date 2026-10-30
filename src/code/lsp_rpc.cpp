#include "lsp_rpc.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <exception>
#include <limits>
#include <mutex>
#include <set>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace wb::code::detail {

namespace {

using Clock = std::chrono::steady_clock;

std::atomic<std::uint64_t> gDrainJobsRun{0};

constexpr std::string_view kPublishDiagnostics = "textDocument/publishDiagnostics";

// "Content-Length: N\r\n\r\n" + the compact JSON.
std::string frameOf(const Json& message) {
    std::string body;
    message.dumpTo(body);
    std::string out = "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
    out += body;
    return out;
}

Json envelope() {
    Json m = Json::object();
    m.set("jsonrpc", "2.0");
    return m;
}

Clock::time_point deadlineAfter(Clock::time_point now, double seconds) {
    // Not positive, NaN or absurdly long: no deadline.
    if (!(seconds > 0) || seconds > 1e9) return Clock::time_point::max();
    return now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
}

void raiseMax(std::atomic<std::size_t>& peak, std::size_t value) {
    std::size_t seen = peak.load(std::memory_order_relaxed);
    while (value > seen && !peak.compare_exchange_weak(seen, value, std::memory_order_relaxed)) {
    }
}

bool isSpace(char c) { return c == ' ' || c == '\t'; }

std::string_view trim(std::string_view s) {
    while (!s.empty() && isSpace(s.front())) s.remove_prefix(1);
    while (!s.empty() && isSpace(s.back())) s.remove_suffix(1);
    return s;
}

bool equalsAsciiNoCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x = static_cast<char>(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = static_cast<char>(y - 'A' + 'a');
        if (x != y) return false;
    }
    return true;
}

// The header block (without its final "\r\n\r\n"): Content-Length is required, decimal digits
// only (no sign, no overflow: P9e); other headers are ignored.
std::optional<std::uint64_t> contentLength(std::string_view block) {
    std::optional<std::uint64_t> length;
    while (!block.empty()) {
        const std::size_t eol = block.find("\r\n");
        const std::string_view line = block.substr(0, eol);
        block = eol == std::string_view::npos ? std::string_view{} : block.substr(eol + 2);
        const std::size_t colon = line.find(':');
        if (colon == std::string_view::npos) return std::nullopt;
        if (!equalsAsciiNoCase(trim(line.substr(0, colon)), "content-length")) continue;
        const std::string_view value = trim(line.substr(colon + 1));
        if (value.empty() || value.front() < '0' || value.front() > '9') return std::nullopt;
        std::uint64_t n = 0;
        const auto [ptr, ec] = std::from_chars(value.data(), value.data() + value.size(), n);
        if (ec != std::errc{} || ptr != value.data() + value.size()) return std::nullopt;
        length = n;
    }
    return length;
}

enum class OutKind : std::uint8_t { Message, Request, Cancel, Shutdown };

// UI -> I/O: a serialised frame plus what the I/O thread must know about it.
struct OutFrame {
    std::string bytes;
    OutKind kind = OutKind::Message;
    std::int64_t id = 0;  // the request's id, or the cancelled request's id
    std::string method;   // a request's method (timeouts, completion truncation)
};

enum class InKind : std::uint8_t { Notification, ServerRequest, Response, TimedOut, Failed, Exited };

// I/O -> UI.
struct InMsg {
    InKind kind = InKind::Notification;
    std::uint64_t seq = 0;
    std::string method;  // Notification, ServerRequest
    Json value;          // params; a response's result or error object
    std::string uri;     // a queued publishDiagnostics' uri (coalescing)
    std::int64_t id = 0; // Response, TimedOut
    bool ok = false;     // Response
    std::string reason;  // Failed
    std::optional<int> code;  // Exited
};

// The destructor's view of the I/O thread's end, shared so a detached thread can still signal it.
struct ThreadEnd {
    std::mutex m;
    std::condition_variable cv;
    bool loopDone = false;
    bool transportDone = false;
};

}  // namespace

struct RpcConnection::State {
    State(Context& c, RpcConfig cfg, RpcHandlers h)
        : ctx(c),
          config(std::move(cfg)),
          maxMessage(config.maxMessageBytes == 0 ? kMaxMessageBytes : config.maxMessageBytes),
          outboxCap(maxOutboxBytes(maxMessage)),
          handlers(std::move(h)) {}

    // Immutable after construction (read by both threads).
    Context& ctx;
    const RpcConfig config;
    const std::size_t maxMessage;
    const std::size_t outboxCap;
    std::weak_ptr<State> self;  // set before the thread starts, never changed
    const std::shared_ptr<ThreadEnd> end = std::make_shared<ThreadEnd>();

    // UI -> I/O, under outMx.
    std::mutex outMx;
    std::condition_variable cv;
    std::deque<OutFrame> outbox;
    bool wake = false;
    bool gracefulStop = false;
    bool hardStop = false;
    bool destroying = false;
    std::optional<std::string> failRequest;

    // I/O -> UI, under inMx.
    std::mutex inMx;
    std::deque<InMsg> inbox;
    std::uint64_t nextSeq = 0;
    std::unordered_map<std::string, std::uint64_t> queuedPublish;  // uri -> seq in the inbox
    std::set<std::string> openUris;
    bool drainPending = false;

    // The stderr tail, under errMx.
    mutable std::mutex errMx;
    std::string errTail;

    // Counters.
    std::atomic<std::uint64_t> sent{0}, received{0}, malformed{0}, dropped{0}, coalesced{0}, truncated{0},
        cancelled{0}, lateAnswers{0}, unknownIds{0}, drainJobs{0};
    std::atomic<std::size_t> outboxBytes{0}, outboxPeak{0}, inboxPeak{0};
    std::atomic<bool> failedFlag{false};
    std::atomic<bool> ioDone{false};

    // UI thread only.
    RpcHandlers handlers;
    std::unordered_map<std::int64_t, std::function<void(RpcResult)>> callbacks;
    std::int64_t nextId = 1;
    bool closed = false;    // the connection was destroyed: a running drain stops
    bool finished = false;  // Failed or Exited was delivered
    bool stopping = false;

    // Both threads (the counters are atomics; the outbox is under outMx).
    void queueFrame(OutFrame f) {
        const std::size_t size = f.bytes.size();
        outbox.push_back(std::move(f));
        raiseMax(outboxPeak, outboxBytes.fetch_add(size, std::memory_order_relaxed) + size);
        sent.fetch_add(1, std::memory_order_relaxed);
    }

    // UI thread: queues a frame, or fails the connection when the outbox is past its cap.
    bool push(OutFrame f) {
        {
            std::lock_guard lock(outMx);
            if (outboxBytes.load(std::memory_order_relaxed) + f.bytes.size() > outboxCap) {
                if (!failRequest) failRequest = "server stopped reading its input";
                failedFlag.store(true);
                wake = true;
                cv.notify_one();
                return false;
            }
            queueFrame(std::move(f));
            wake = true;
        }
        cv.notify_one();
        return true;
    }

    bool acceptsOutput() const { return !finished && !stopping && !failedFlag.load() && !ioDone.load(); }

    static void postDrain(Context& c, const std::weak_ptr<State>& w) {
        c.post([w] { drain(w); });
    }

    // I/O thread: queues a message for the UI under the inbox rules and posts a drain job when
    // none is pending. May throw (Context::post through a throwing wake hook); the job is queued
    // then (Context::post's contract), so drainPending stays right.
    void deliver(InMsg m) {
        bool post = false;
        {
            std::lock_guard lock(inMx);
            const bool full = inbox.size() >= kMaxInboxMessages;
            if (m.kind == InKind::Notification && m.method == kPublishDiagnostics) {
                m.uri = std::string(m.value["uri"].asString());
                if (auto it = queuedPublish.find(m.uri); it != queuedPublish.end()) {
                    inbox[static_cast<std::size_t>(it->second - inbox.front().seq)].value = std::move(m.value);
                    coalesced.fetch_add(1, std::memory_order_relaxed);
                    return;
                }
                if (full && !openUris.contains(m.uri)) {
                    dropped.fetch_add(1, std::memory_order_relaxed);
                    return;
                }
            } else if (full && (m.kind == InKind::Notification || m.kind == InKind::ServerRequest)) {
                // Responses, timeouts and the final entry are never dropped: they are bounded by
                // our own requests.
                dropped.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            m.seq = nextSeq++;
            if (!m.uri.empty()) queuedPublish[m.uri] = m.seq;
            inbox.push_back(std::move(m));
            raiseMax(inboxPeak, inbox.size());
            if (!drainPending) {
                drainPending = true;
                post = true;
            }
        }
        if (post) postDrain(ctx, self);
    }

    // UI thread: one drain job.
    static void drain(const std::weak_ptr<State>& w) {
        const std::shared_ptr<State> s = w.lock();
        if (!s) return;
        gDrainJobsRun.fetch_add(1, std::memory_order_relaxed);
        s->drainJobs.fetch_add(1, std::memory_order_relaxed);
        // Runs on return and on unwind (a handler threw): clears "pending" or re-posts while
        // messages remain, so the drain never stalls (P4).
        struct Guard {
            State& st;
            ~Guard() {
                if (st.closed) return;
                bool more = false;
                {
                    std::lock_guard lock(st.inMx);
                    more = !st.inbox.empty();
                    if (!more) st.drainPending = false;
                }
                if (more) {
                    try {
                        postDrain(st.ctx, st.self);
                    } catch (...) {
                        // A throwing wake hook: the job is queued anyway (Context::post).
                    }
                }
            }
        } guard{*s};
        for (std::size_t n = 0; n < kDrainMessagesPerUpdate && !s->closed; ++n) {
            InMsg m;
            {
                std::lock_guard lock(s->inMx);
                if (s->inbox.empty()) break;
                m = std::move(s->inbox.front());
                s->inbox.pop_front();
                if (!m.uri.empty()) {
                    auto it = s->queuedPublish.find(m.uri);
                    if (it != s->queuedPublish.end() && it->second == m.seq) s->queuedPublish.erase(it);
                }
            }
            s->handle(std::move(m));  // popped first: a throwing handler consumed its message
        }
    }

    // UI thread.
    void handle(InMsg m) {
        if (finished) return;
        switch (m.kind) {
        case InKind::Notification:
            if (handlers.notification) handlers.notification(m.method, m.value);
            break;
        case InKind::ServerRequest:
            if (handlers.serverRequest) handlers.serverRequest(m.method, m.value);
            break;
        case InKind::Response: {
            auto it = callbacks.find(m.id);
            if (it == callbacks.end()) {
                // Cancelled while its answer waited in the inbox.
                lateAnswers.fetch_add(1, std::memory_order_relaxed);
                break;
            }
            const auto callback = std::move(it->second);
            callbacks.erase(it);
            if (callback) callback(RpcResult{m.ok, std::move(m.value)});
            break;
        }
        case InKind::TimedOut:
            callbacks.erase(m.id);  // never run; destroyed here, on the UI thread
            break;
        case InKind::Failed: {
            finished = true;
            const auto dropping = std::exchange(callbacks, {});
            if (handlers.failed) handlers.failed(std::move(m.reason));
            break;
        }
        case InKind::Exited: {
            finished = true;
            const auto dropping = std::exchange(callbacks, {});
            if (handlers.exited) handlers.exited(m.code);
            break;
        }
        }
    }
};

namespace {

// The I/O thread's loop. Owns everything the I/O side keeps; touches the State only through its
// mutexes, atomics and immutable members.
class IoLoop {
public:
    IoLoop(RpcConnection::State& s, LspTransport& t) : s_(s), t_(t), chunk_(RpcConnection::kReadChunk) {}

    void run() {
        for (;;) {
            try {
                if (!turn()) return;
            } catch (const std::exception& e) {
                fail(e.what());
                return;
            } catch (...) {
                fail("unknown exception on the LSP I/O thread");
                return;
            }
        }
    }

private:
    using State = RpcConnection::State;

    enum class Phase : std::uint8_t { Running, ShutdownSent, ExitQueued, Terminated };

    struct Pending {
        std::string method;
        Clock::time_point deadline;
    };

    struct WriteFrame {
        std::string bytes;
    };

    // One turn; false when the loop is over.
    bool turn() {
        bool moved = false;
        bool destroying = false, hard = false;
        std::optional<std::string> failRequest;
        std::deque<OutFrame> frames;
        {
            std::lock_guard lock(s_.outMx);
            destroying = s_.destroying;
            hard = s_.hardStop;
            failRequest = std::move(s_.failRequest);
            s_.failRequest.reset();
            frames.swap(s_.outbox);
            s_.wake = false;
        }
        const auto now = Clock::now();
        for (OutFrame& f : frames) take(std::move(f), now);
        moved = moved || !frames.empty();

        if (destroying) {
            // Nobody listens any more: exit if it fits now, close input; the thread terminates
            // the transport after the destructor stopped waiting for this loop.
            stopNow();
            return false;
        }
        if (failRequest) {
            fail(std::move(*failRequest));
            return false;
        }
        if (hard && phase_ != Phase::Terminated) {
            stopNow();
            t_.terminate();
            phase_ = Phase::Terminated;
        }

        moved = write() || moved;
        moved = readOut() || moved;
        if (failed_) return false;
        moved = readErr() || moved;

        if (!exitCode_) {
            exitCode_ = t_.exitCode();
            if (exitCode_) exitSeen_ = now;
        }
        if (exitCode_ || phase_ == Phase::Terminated) {
            // P7: drain both streams to Closed/Error (one chunk each per turn) for at most
            // kIdleWaitMaxMs, so the last answer and the stderr tail are not lost to the reap.
            if (!exitCode_) {
                // terminate() returned without a code: report what there is once drained.
                if (exitSeen_ == Clock::time_point{}) exitSeen_ = now;
            }
            const bool drained = outClosed_ && errClosed_;
            if (drained || now - exitSeen_ >= std::chrono::milliseconds(RpcConnection::kIdleWaitMaxMs)) {
                InMsg m;
                m.kind = InKind::Exited;
                m.code = exitCode_;
                s_.deliver(std::move(m));
                return false;
            }
            if (!moved) idle(1);
            return true;
        }

        checkTimeouts(now);
        if (failed_) return false;
        stopPhases(now);

        if (moved) {
            backoffMs_ = RpcConnection::kIdleWaitMinMs;
        } else {
            idle(backoffMs_);
            backoffMs_ = std::min(backoffMs_ * 2, RpcConnection::kIdleWaitMaxMs);
        }
        return true;
    }

    void idle(int ms) {
        std::unique_lock lock(s_.outMx);
        s_.cv.wait_for(lock, std::chrono::milliseconds(ms), [&] { return s_.wake || s_.destroying; });
    }

    // A frame from the UI.
    void take(OutFrame f, Clock::time_point now) {
        switch (f.kind) {
        case OutKind::Request: {
            const double seconds = f.method == "initialize" ? s_.config.initializeTimeoutSeconds
                                                            : s_.config.requestTimeoutSeconds;
            pending_[f.id] = {std::move(f.method), deadlineAfter(now, seconds)};
            maxIssued_ = std::max(maxIssued_, f.id);
            break;
        }
        case OutKind::Shutdown:
            pending_[f.id] = {"shutdown", Clock::time_point::max()};
            maxIssued_ = std::max(maxIssued_, f.id);
            shutdownId_ = f.id;
            if (phase_ == Phase::Running) {
                phase_ = Phase::ShutdownSent;
                phaseDeadline_ = deadlineAfter(now, s_.config.shutdownGraceSeconds);
                if (phaseDeadline_ == Clock::time_point::max()) phaseDeadline_ = now;
            }
            break;
        case OutKind::Cancel:
            pending_.erase(f.id);
            break;
        case OutKind::Message:
            break;
        }
        writeQ_.push_back({std::move(f.bytes)});
    }

    // A frame made on this thread (our answers, cancels for timeouts, exit).
    void queueOwn(const Json& message) {
        std::string bytes = frameOf(message);
        const std::size_t size = bytes.size();
        writeQ_.push_back({std::move(bytes)});
        raiseMax(s_.outboxPeak, s_.outboxBytes.fetch_add(size, std::memory_order_relaxed) + size);
        s_.sent.fetch_add(1, std::memory_order_relaxed);
    }

    void dropWrites() {
        std::size_t bytes = 0;
        for (const WriteFrame& f : writeQ_) bytes += f.bytes.size();
        bytes -= writeOffset_;
        writeQ_.clear();
        writeOffset_ = 0;
        s_.outboxBytes.fetch_sub(bytes, std::memory_order_relaxed);
    }

    bool write() {
        bool moved = false;
        while (!writeQ_.empty() && !inputDead_) {
            const std::string& f = writeQ_.front().bytes;
            const auto rest = std::as_bytes(std::span(f.data() + writeOffset_, f.size() - writeOffset_));
            const IoResult r = t_.write(rest);
            const std::size_t n = std::min(r.bytes, rest.size());
            if (n > 0) {
                writeOffset_ += n;
                s_.outboxBytes.fetch_sub(n, std::memory_order_relaxed);
                moved = true;
                if (writeOffset_ == f.size()) {
                    writeQ_.pop_front();
                    writeOffset_ = 0;
                }
            }
            if (r.status == IoStatus::Closed || r.status == IoStatus::Error) {
                inputDead_ = true;  // the server is gone: what is left can never be written
                dropWrites();
                break;
            }
            if (n == 0) break;  // the server is not reading: never waited on
        }
        if (inputDead_ && !writeQ_.empty()) dropWrites();
        return moved;
    }

    // Not graceful: exit if it fits now (never inside a partly written frame), close input.
    void stopNow() {
        if (stoppedNow_) return;
        stoppedNow_ = true;
        const bool between = writeOffset_ == 0;
        dropWrites();
        if (!inputDead_ && between) {
            Json exit = envelope();
            exit.set("method", "exit");
            const std::string bytes = frameOf(exit);
            (void)t_.write(std::as_bytes(std::span(bytes.data(), bytes.size())));
        }
        t_.closeInput();
        inputDead_ = true;
    }

    bool readOut() {
        if (outClosed_) return false;
        const IoResult r = t_.read(chunk_);
        const std::size_t n = std::min(r.bytes, chunk_.size());
        if (n > 0) in_.append(reinterpret_cast<const char*>(chunk_.data()), n);
        if (r.status == IoStatus::Closed || r.status == IoStatus::Error) outClosed_ = true;
        if (n > 0) frameMessages();  // bytes that came with Closed/Error are framed first (P7)
        return n > 0;
    }

    bool readErr() {
        if (errClosed_) return false;
        const IoResult r = t_.readError(chunk_);
        const std::size_t n = std::min(r.bytes, chunk_.size());
        if (n > 0) {
            std::lock_guard lock(s_.errMx);
            s_.errTail.append(reinterpret_cast<const char*>(chunk_.data()), n);
            if (s_.errTail.size() > RpcConnection::kStderrKeepBytes)
                s_.errTail.erase(0, s_.errTail.size() - RpcConnection::kStderrKeepBytes);
        }
        if (r.status == IoStatus::Closed || r.status == IoStatus::Error) errClosed_ = true;
        return n > 0;
    }

    void frameMessages() {
        constexpr std::size_t kNone = std::numeric_limits<std::size_t>::max();
        while (!failed_) {
            const std::string_view avail(in_.data() + inPos_, in_.size() - inPos_);
            if (bodyLength_ == kNone) {
                const std::size_t end = avail.find("\r\n\r\n");
                if (end == std::string_view::npos) {
                    if (avail.size() >= RpcConnection::kMaxHeaderBytes) fail("malformed message header");
                    break;
                }
                if (end + 4 > RpcConnection::kMaxHeaderBytes) {
                    fail("malformed message header");
                    break;
                }
                const auto length = contentLength(avail.substr(0, end));
                if (!length) {
                    fail("malformed message header");
                    break;
                }
                if (*length > s_.maxMessage) {
                    fail("message over " + std::to_string(s_.maxMessage) + " bytes");
                    break;
                }
                bodyLength_ = static_cast<std::size_t>(*length);
                inPos_ += end + 4;
                continue;
            }
            if (avail.size() < bodyLength_) break;
            const std::string_view body = avail.substr(0, bodyLength_);
            inPos_ += bodyLength_;
            bodyLength_ = kNone;
            s_.received.fetch_add(1, std::memory_order_relaxed);
            handleBody(body);
        }
        if (inPos_ == in_.size()) {
            in_.clear();
            inPos_ = 0;
        } else if (inPos_ > RpcConnection::kReadChunk && inPos_ > in_.size() / 2) {
            in_.erase(0, inPos_);
            inPos_ = 0;
        }
    }

    void handleBody(std::string_view body) {
        JsonLimits limits;
        limits.maxBytes = s_.maxMessage;
        std::optional<Json> parsed = parseJson(body, nullptr, limits);
        if (!parsed || parsed->type() != Json::Type::Object) {
            s_.malformed.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        const Json& msg = *parsed;
        const Json* method = msg.find("method");
        const Json* id = msg.find("id");
        if (method) {
            if (method->type() != Json::Type::String) {
                s_.malformed.fetch_add(1, std::memory_order_relaxed);
            } else if (id && !id->isNull()) {
                serverRequest(msg, std::string(method->asString()));
            } else {
                notification(msg, std::string(method->asString()));
            }
        } else if (id) {
            response(msg);
        } else {
            s_.malformed.fetch_add(1, std::memory_order_relaxed);
        }
    }

    // A copy of `object` with member `key` cut to `keep` elements (counted truncated).
    Json truncatedCopy(const Json& object, std::string_view key, std::size_t keep, bool markIncomplete) {
        Json::Object members;
        members.reserve(object.size() + 1);
        for (const auto& [k, v] : object.asObject()) {
            if (k == key && v.type() == Json::Type::Array && v.size() > keep) {
                const Json::Array& all = v.asArray();
                s_.truncated.fetch_add(all.size() - keep, std::memory_order_relaxed);
                members.emplace_back(k, Json(Json::Array(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(keep))));
            } else if (!(markIncomplete && k == "isIncomplete")) {
                members.emplace_back(k, v);
            }
        }
        if (markIncomplete) members.emplace_back("isIncomplete", Json(true));
        return Json(std::move(members));
    }

    void notification(const Json& msg, std::string method) {
        InMsg m;
        m.kind = InKind::Notification;
        const Json& params = msg["params"];
        if (method == kPublishDiagnostics && params["diagnostics"].size() > RpcConnection::kMaxDiagnosticsPerPublish) {
            m.value = truncatedCopy(params, "diagnostics", RpcConnection::kMaxDiagnosticsPerPublish, false);
        } else {
            m.value = params;
        }
        m.method = std::move(method);
        s_.deliver(std::move(m));
    }

    // Looks a dot-path section up in the settings (null when missing; all of them when empty).
    Json section(std::string_view path) const {
        const Json* cur = &s_.config.settings;
        while (!path.empty()) {
            const std::size_t dot = path.find('.');
            cur = cur->find(path.substr(0, dot));
            if (!cur) return Json();
            path = dot == std::string_view::npos ? std::string_view{} : path.substr(dot + 1);
        }
        return *cur;
    }

    // Answered here, from the configuration copied at start; then shown to the UI.
    void serverRequest(const Json& msg, std::string method) {
        const Json& params = msg["params"];
        Json reply = envelope();
        reply.set("id", msg["id"]);
        if (method == "workspace/configuration") {
            Json result = Json::array();
            for (const Json& item : params["items"].asArray()) result.push(section(item["section"].asString()));
            reply.set("result", std::move(result));
        } else if (method == "client/registerCapability" || method == "client/unregisterCapability" ||
                   method == "window/workDoneProgress/create" || method == "window/showMessageRequest") {
            reply.set("result", nullptr);
        } else if (method == "workspace/workspaceFolders") {
            if (s_.config.rootUri.empty()) {
                reply.set("result", nullptr);
            } else {
                const std::string& uri = s_.config.rootUri;
                std::string_view name(uri);
                while (name.size() > 1 && name.back() == '/') name.remove_suffix(1);
                if (const std::size_t slash = name.rfind('/'); slash != std::string_view::npos) name.remove_prefix(slash + 1);
                Json folder = Json::object();
                folder.set("uri", uri);
                folder.set("name", name);
                reply.set("result", Json(Json::Array{std::move(folder)}));
            }
        } else {
            Json error = Json::object();
            error.set("code", -32601);
            error.set("message", "Method not found");
            reply.set("error", std::move(error));
        }
        queueOwn(reply);

        if (method == "window/showMessageRequest") {
            InMsg shown;
            shown.kind = InKind::Notification;
            shown.method = "window/showMessage";
            shown.value = params;
            s_.deliver(std::move(shown));
        }
        InMsg m;
        m.kind = InKind::ServerRequest;
        m.method = std::move(method);
        m.value = params;
        s_.deliver(std::move(m));
    }

    void response(const Json& msg) {
        const Json& id = msg["id"];
        if (id.type() != Json::Type::Int) {
            s_.unknownIds.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        const std::int64_t n = id.asInt();
        auto it = pending_.find(n);
        if (it == pending_.end()) {
            // Cancelled, timed out or answered before; or never issued.
            auto& counter = n >= 1 && n <= maxIssued_ ? s_.lateAnswers : s_.unknownIds;
            counter.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        const std::string method = std::move(it->second.method);
        pending_.erase(it);
        if (n == shutdownId_) {
            shutdownAnswered_ = true;
            return;
        }
        InMsg m;
        m.kind = InKind::Response;
        m.id = n;
        const Json* error = msg.find("error");
        m.ok = error == nullptr;
        if (!m.ok) {
            m.value = *error;
        } else {
            const Json& result = msg["result"];
            const std::size_t keep = RpcConnection::kMaxCompletionItems + 1;
            if (method == "textDocument/completion" && result.type() == Json::Type::Array && result.size() > keep) {
                Json list = Json::object();
                list.set("items", result);
                m.value = truncatedCopy(list, "items", keep, true);
            } else if (method == "textDocument/completion" && result["items"].size() > keep) {
                m.value = truncatedCopy(result, "items", keep, true);
            } else {
                m.value = result;
            }
        }
        s_.deliver(std::move(m));
    }

    void checkTimeouts(Clock::time_point now) {
        for (auto it = pending_.begin(); it != pending_.end();) {
            if (it->second.deadline > now) {
                ++it;
                continue;
            }
            if (it->second.method == "initialize") {
                fail("initialize timed out");
                return;
            }
            const std::int64_t id = it->first;
            it = pending_.erase(it);
            Json params = Json::object();
            params.set("id", id);
            Json cancel = envelope();
            cancel.set("method", "$/cancelRequest");
            cancel.set("params", std::move(params));
            queueOwn(cancel);
            s_.cancelled.fetch_add(1, std::memory_order_relaxed);
            InMsg m;
            m.kind = InKind::TimedOut;
            m.id = id;
            s_.deliver(std::move(m));
        }
    }

    // stop(true): shutdown (queued by the UI), then exit and close input on its answer or the
    // grace, then terminate after the exit grace.
    void stopPhases(Clock::time_point now) {
        if (phase_ == Phase::ShutdownSent && (shutdownAnswered_ || now >= phaseDeadline_)) {
            Json exit = envelope();
            exit.set("method", "exit");
            queueOwn(exit);
            phase_ = Phase::ExitQueued;
            phaseDeadline_ = deadlineAfter(now, s_.config.exitGraceSeconds);
            if (phaseDeadline_ == Clock::time_point::max()) phaseDeadline_ = now;
            write();
        }
        if (phase_ == Phase::ExitQueued) {
            if ((writeQ_.empty() || inputDead_) && !inputClosed_) {
                t_.closeInput();
                inputClosed_ = true;
            }
            if (now >= phaseDeadline_) {
                stopNow();
                t_.terminate();
                phase_ = Phase::Terminated;
            }
        }
    }

    // Fails the connection once: the UI hears it from the inbox; the loop ends and the thread
    // terminates the transport. Never throws.
    void fail(std::string reason) {
        if (failed_) return;
        failed_ = true;
        s_.failedFlag.store(true);
        try {
            InMsg m;
            m.kind = InKind::Failed;
            m.reason = std::move(reason);
            s_.deliver(std::move(m));
        } catch (...) {
            // A throwing wake hook: the drain job is queued anyway (Context::post), and so is
            // the entry (deliver queues before it posts).
        }
    }

    State& s_;
    LspTransport& t_;
    std::vector<std::byte> chunk_;
    std::deque<WriteFrame> writeQ_;
    std::size_t writeOffset_ = 0;
    std::unordered_map<std::int64_t, Pending> pending_;
    std::int64_t maxIssued_ = 0;
    std::int64_t shutdownId_ = 0;
    bool shutdownAnswered_ = false;
    std::string in_;
    std::size_t inPos_ = 0;
    std::size_t bodyLength_ = std::numeric_limits<std::size_t>::max();
    bool outClosed_ = false;
    bool errClosed_ = false;
    bool inputDead_ = false;
    bool inputClosed_ = false;
    bool stoppedNow_ = false;
    bool failed_ = false;
    std::optional<int> exitCode_;
    Clock::time_point exitSeen_{};
    Phase phase_ = Phase::Running;
    Clock::time_point phaseDeadline_{};
    int backoffMs_ = RpcConnection::kIdleWaitMinMs;
};

}  // namespace

std::uint64_t drainJobsRun() {
    return gDrainJobsRun.load(std::memory_order_relaxed);
}

RpcConnection::RpcConnection(Context& ctx, std::unique_ptr<LspTransport> t, RpcConfig config, RpcHandlers handlers)
    : state_(std::make_shared<State>(ctx, std::move(config), std::move(handlers))) {
    state_->self = state_;
    if (!t) {
        state_->failedFlag.store(true);
        state_->ioDone.store(true);
        return;
    }
    // The thread gets the State by pointer (it outlives the loop: the destructor waits for
    // loopDone before releasing it), the end signal by shared_ptr (it may outlive the State if the
    // thread is detached) and the transport by value (destroyed on this thread, never the UI's).
    thread_ = std::thread([s = state_.get(), end = state_->end, transport = std::move(t)]() mutable {
        {
            IoLoop loop(*s, *transport);
            loop.run();
        }
        s->ioDone.store(true);
        {
            std::lock_guard lock(end->m);
            end->loopDone = true;
        }
        end->cv.notify_all();
        // From here on the State may be gone: only the transport and `end` are touched.
        try {
            transport->terminate();
        } catch (...) {
        }
        transport.reset();
        {
            std::lock_guard lock(end->m);
            end->transportDone = true;
        }
        end->cv.notify_all();
    });
}

RpcConnection::~RpcConnection() {
    State& s = *state_;
    s.closed = true;
    {
        std::lock_guard lock(s.outMx);
        s.destroying = true;
        s.wake = true;
    }
    s.cv.notify_all();
    if (thread_.joinable()) {
        const std::shared_ptr<ThreadEnd> end = s.end;
        std::unique_lock lock(end->m);
        end->cv.wait(lock, [&] { return end->loopDone; });
        const bool done = end->cv.wait_for(lock, std::chrono::duration<double>(kTerminateWaitSeconds),
                                           [&] { return end->transportDone; });
        lock.unlock();
        if (done) {
            thread_.join();
        } else {
            thread_.detach();  // the transport cannot be reaped; never block the UI on it
        }
    }
    // state_ is released here, on the UI thread (or by a drain job still running a handler).
}

std::int64_t RpcConnection::request(std::string method, Json params, std::function<void(RpcResult)> onReply) {
    State& s = *state_;
    if (!s.acceptsOutput()) return 0;
    const std::int64_t id = s.nextId++;
    Json msg = envelope();
    msg.set("id", id);
    msg.set("method", method);
    if (!params.isNull()) msg.set("params", std::move(params));
    OutFrame f{frameOf(msg), OutKind::Request, id, std::move(method)};
    s.callbacks[id] = std::move(onReply);
    if (!s.push(std::move(f))) {
        s.callbacks.erase(id);
        return 0;
    }
    return id;
}

void RpcConnection::notify(std::string method, Json params) {
    State& s = *state_;
    if (!s.acceptsOutput()) return;
    Json msg = envelope();
    msg.set("method", std::move(method));
    if (!params.isNull()) msg.set("params", std::move(params));
    s.push(OutFrame{frameOf(msg), OutKind::Message, 0, {}});
}

void RpcConnection::cancel(std::int64_t id) {
    State& s = *state_;
    auto it = s.callbacks.find(id);
    if (it == s.callbacks.end()) return;
    const auto dropped = std::move(it->second);
    s.callbacks.erase(it);
    if (!s.acceptsOutput()) return;
    Json params = Json::object();
    params.set("id", id);
    Json msg = envelope();
    msg.set("method", "$/cancelRequest");
    msg.set("params", std::move(params));
    if (s.push(OutFrame{frameOf(msg), OutKind::Cancel, id, {}})) s.cancelled.fetch_add(1, std::memory_order_relaxed);
}

void RpcConnection::stop(bool graceful) {
    State& s = *state_;
    if (s.finished || s.failedFlag.load() || s.ioDone.load()) return;
    if (graceful) {
        if (s.stopping) return;
        s.stopping = true;
        const std::int64_t id = s.nextId++;
        Json msg = envelope();
        msg.set("id", id);
        msg.set("method", "shutdown");
        s.push(OutFrame{frameOf(msg), OutKind::Shutdown, id, "shutdown"});
        return;
    }
    s.stopping = true;
    {
        std::lock_guard lock(s.outMx);
        s.hardStop = true;
        s.wake = true;
    }
    s.cv.notify_one();
}

bool RpcConnection::failed() const {
    return state_->failedFlag.load();
}

std::string RpcConnection::errorOutput() const {
    std::lock_guard lock(state_->errMx);
    return state_->errTail;
}

RpcStats RpcConnection::stats() const {
    const State& s = *state_;
    constexpr auto r = std::memory_order_relaxed;
    RpcStats out;
    out.sent = s.sent.load(r);
    out.received = s.received.load(r);
    out.malformed = s.malformed.load(r);
    out.dropped = s.dropped.load(r);
    out.coalesced = s.coalesced.load(r);
    out.truncated = s.truncated.load(r);
    out.cancelled = s.cancelled.load(r);
    out.lateAnswers = s.lateAnswers.load(r);
    out.unknownIds = s.unknownIds.load(r);
    out.drainJobs = s.drainJobs.load(r);
    out.outboxBytes = s.outboxBytes.load(r);
    out.outboxPeakBytes = s.outboxPeak.load(r);
    out.inboxPeakMessages = s.inboxPeak.load(r);
    return out;
}

void RpcConnection::openUri(std::string uri) {
    std::lock_guard lock(state_->inMx);
    state_->openUris.insert(std::move(uri));
}

void RpcConnection::closeUri(const std::string& uri) {
    std::lock_guard lock(state_->inMx);
    state_->openUris.erase(uri);
}

}  // namespace wb::code::detail
