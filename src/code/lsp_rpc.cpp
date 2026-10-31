#include "lsp_rpc.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <exception>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include "widgetbox/code/uri.hpp"

namespace wb::code::detail {

using Clock = std::chrono::steady_clock;

namespace {


std::atomic<std::uint64_t> gDrainJobsRun{0};
std::atomic<std::uint64_t> gIoThreadsStarted{0};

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
// only (no sign, no overflow: P9e); a repeated Content-Length must repeat the same value (two
// different lengths are ambiguous framing); other headers are ignored.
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
        if (length && *length != n) return std::nullopt;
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
    std::size_t bytes = 0;  // the body's size, counted against the inbox's byte bound
    bool ok = false;     // Response
    std::string reason;  // Failed
    std::optional<int> code;  // Exited
};

// The destructor's view of the I/O thread's end, shared so a detached thread can still signal it.
struct ThreadEnd {
    std::mutex m;
    std::condition_variable cv;
    bool done = false;  // the loop ended and the transport was terminated and destroyed
};

}  // namespace

// What both threads touch. Co-owned by the I/O thread, so a detached thread never dangles; it
// holds no UI object (no handler, no callback), so destroying it on the I/O thread is harmless.
struct RpcConnection::Core {
    Core(Context& c, RpcConfig cfg)
        : ctx(c),
          config(std::move(cfg)),
          maxMessage(config.maxMessageBytes == 0 ? kMaxMessageBytes : config.maxMessageBytes),
          outboxCap(maxOutboxBytes(maxMessage)),
          inboxCap(maxInboxBytes(maxMessage)) {}

    // Immutable after construction (read by both threads). ctx is used by the I/O thread only for
    // post(), and only while the post gate is open.
    Context& ctx;
    const RpcConfig config;
    const std::size_t maxMessage;
    const std::size_t outboxCap;
    const std::size_t inboxCap;
    std::weak_ptr<State> drainTarget;  // set before the thread starts, never changed

    // The clock of timeouts and grace periods.
    Clock::time_point now() const { return config.now ? config.now() : Clock::now(); }

    // UI -> I/O, under outMx.
    std::mutex outMx;
    std::condition_variable cv;
    std::deque<OutFrame> outbox;
    bool wake = false;
    bool hardStop = false;
    // stopAfter(): the time point (of the connection's clock, taken by the caller at the call)
    // of a pending hard stop; time_point::max() cancels a pending one.
    std::optional<Clock::time_point> stopAfter;
    bool destroying = false;
    std::optional<std::string> failRequest;

    // I/O -> UI, under inMx.
    std::mutex inMx;
    std::deque<InMsg> inbox;
    std::size_t inboxBytes = 0;  // the queued messages' InMsg::bytes
    std::uint64_t nextSeq = 0;
    std::unordered_map<std::string, std::uint64_t> queuedPublish;  // uri -> seq in the inbox
    std::set<std::string> openUris;
    // The open uris' paths (uriToPath), counted per uri in openUris: a publish whose uri the
    // server wrote differently ("file:///c%3A/x" for "file:///C:/x") still counts as open.
    std::map<std::string, int> openPaths;
    bool drainPending = false;

    // The post gate: the I/O thread posts only under postMx while it is open; the destructor
    // closes it, so nothing is posted after the destructor returned.
    std::mutex postMx;
    bool postOpen = true;

    // The stderr tail, under errMx.
    mutable std::mutex errMx;
    std::string errTail;

    // Counters.
    std::atomic<std::uint64_t> sent{0}, received{0}, malformed{0}, dropped{0}, coalesced{0}, truncated{0},
        cancelled{0}, lateAnswers{0}, unknownIds{0}, drainJobs{0};
    std::atomic<std::size_t> outboxBytes{0}, outboxPeak{0}, inboxPeak{0};
    std::atomic<bool> failedFlag{false};
    std::atomic<bool> ioDone{false};

    // UI thread, under outMx: queues a frame.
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
                if (!failRequest) failRequest = std::string(kOutboxFull);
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

    static constexpr std::string_view kOutboxFull = "server stopped reading its input";

    // Either thread: queues a message for the UI under the inbox rules and posts a drain job when
    // none is pending. May throw (Context::post through a throwing wake hook); the job is queued
    // then (Context::post's contract), so drainPending stays right.
    void deliver(InMsg m);
    bool openPathOf(const std::string& uri) const;
};

// The UI thread's side: handlers and callbacks. Owned by the connection and, while one runs, by
// a drain job; never by the I/O thread, so it is always destroyed on the UI thread.
struct RpcConnection::State {
    State(std::shared_ptr<Core> c, RpcHandlers h) : core(std::move(c)), handlers(std::move(h)) {}

    const std::shared_ptr<Core> core;
    const std::shared_ptr<ThreadEnd> end = std::make_shared<ThreadEnd>();
    RpcHandlers handlers;
    std::unordered_map<std::int64_t, std::function<void(RpcResult)>> callbacks;
    std::int64_t nextId = 1;
    bool closed = false;    // the connection was destroyed: a running drain stops
    bool finished = false;  // Failed or Exited was delivered
    bool stopping = false;
    bool abandoned = false;  // abandon(): only Failed and Exited are still delivered

    bool acceptsOutput() const {
        return !finished && !stopping && !abandoned && !core->failedFlag.load() && !core->ioDone.load();
    }

    static void postDrain(Context& c, const std::weak_ptr<State>& w) {
        c.post([w] { drain(w); });
    }

    // UI thread: one drain job.
    static void drain(const std::weak_ptr<State>& w) {
        const std::shared_ptr<State> s = w.lock();
        if (!s) return;
        Core& core = *s->core;
        gDrainJobsRun.fetch_add(1, std::memory_order_relaxed);
        core.drainJobs.fetch_add(1, std::memory_order_relaxed);
        // Runs on return and on unwind (a handler threw): clears "pending" or re-posts while
        // messages remain, so the drain never stalls (P4).
        struct Guard {
            State& st;
            ~Guard() {
                if (st.closed) return;
                Core& c = *st.core;
                bool more = false;
                {
                    std::lock_guard lock(c.inMx);
                    more = !c.inbox.empty();
                    if (!more) c.drainPending = false;
                }
                if (more) {
                    try {
                        postDrain(c.ctx, c.drainTarget);
                    } catch (...) {
                        // A throwing wake hook: the job is queued anyway (Context::post).
                    }
                }
            }
        } guard{*s};
        for (std::size_t n = 0; n < kDrainMessagesPerUpdate && !s->closed; ++n) {
            InMsg m;
            {
                std::lock_guard lock(core.inMx);
                if (core.inbox.empty()) break;
                m = std::move(core.inbox.front());
                core.inbox.pop_front();
                core.inboxBytes -= m.bytes;
                if (!m.uri.empty()) {
                    auto it = core.queuedPublish.find(m.uri);
                    if (it != core.queuedPublish.end() && it->second == m.seq) core.queuedPublish.erase(it);
                }
            }
            s->handle(std::move(m));  // popped first: a throwing handler consumed its message
        }
    }

    // UI thread.
    void handle(InMsg m) {
        if (finished) return;
        if (abandoned && m.kind != InKind::Failed && m.kind != InKind::Exited) return;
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
                core->lateAnswers.fetch_add(1, std::memory_order_relaxed);
                break;
            }
            const auto callback = std::move(it->second);
            callbacks.erase(it);
            if (callback) callback(RpcResult{m.ok, std::move(m.value)});
            break;
        }
        case InKind::TimedOut:
            // Never run; destroyed here, on the UI thread.
            if (callbacks.erase(m.id) != 0 && handlers.timedOut) handlers.timedOut(m.id);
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

// Under inMx: whether `uri` names an open document's path.
bool RpcConnection::Core::openPathOf(const std::string& uri) const {
    if (openPaths.empty()) return false;
    const std::optional<std::string> path = uriToPath(uri);
    return path && openPaths.contains(*path);
}

void RpcConnection::Core::deliver(InMsg m) {
    bool post = false;
    {
        std::lock_guard lock(inMx);
        // Full: kMaxInboxMessages queued, or bodies of inboxCap bytes (a stalled UI thread never
        // lets the inbox hold thousands of large messages).
        const bool full = inbox.size() >= kMaxInboxMessages || inboxBytes >= inboxCap;
        if (m.kind == InKind::Notification && m.method == kPublishDiagnostics) {
            m.uri = std::string(m.value["uri"].asString());
            if (auto it = queuedPublish.find(m.uri); it != queuedPublish.end()) {
                InMsg& queued = inbox[static_cast<std::size_t>(it->second - inbox.front().seq)];
                inboxBytes = inboxBytes - queued.bytes + m.bytes;
                queued.bytes = m.bytes;
                queued.value = std::move(m.value);
                coalesced.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            if (full && !openUris.contains(m.uri) && !openPathOf(m.uri)) {
                dropped.fetch_add(1, std::memory_order_relaxed);
                return;
            }
        } else if (full && (m.kind == InKind::Notification || m.kind == InKind::ServerRequest)) {
            // Responses, timeouts and the final entry are never dropped: they are bounded by our
            // own requests.
            dropped.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        m.seq = nextSeq++;
        if (!m.uri.empty()) queuedPublish[m.uri] = m.seq;
        inboxBytes += m.bytes;
        inbox.push_back(std::move(m));
        raiseMax(inboxPeak, inbox.size());
        if (!drainPending) {
            drainPending = true;
            post = true;
        }
    }
    if (post) {
        std::lock_guard gate(postMx);
        if (postOpen) State::postDrain(ctx, drainTarget);
    }
}

namespace {

// The I/O thread's loop. Owns everything the I/O side keeps; touches the Core only through its
// mutexes, atomics and immutable members, and never the UI State.
class IoLoop {
public:
    IoLoop(RpcConnection::Core& s, LspTransport& t) : s_(s), t_(t) {}

    // The thread body. Any exception fails the connection (P4); the thread's own try/catch also
    // covers this object's construction.
    void run() {
        try {
            chunk_.resize(RpcConnection::kReadChunk);
            while (turn()) {
            }
        } catch (const std::exception& e) {
            fail(e.what());
        } catch (...) {
            fail(std::string(kUnknownException));
        }
    }

    static constexpr std::string_view kUnknownException = "unknown exception on the LSP I/O thread";

    // Queues the final Failed entry (the UI hears it from the inbox). Never throws.
    static void failCore(RpcConnection::Core& core, std::string reason) {
        core.failedFlag.store(true);
        try {
            InMsg m;
            m.kind = InKind::Failed;
            m.reason = std::move(reason);
            core.deliver(std::move(m));
        } catch (...) {
            // A throwing wake hook: the drain job and the entry are queued anyway (deliver queues
            // before it posts, and Context::post queues before it calls the hook).
        }
    }

private:
    using Core = RpcConnection::Core;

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
        std::optional<Clock::time_point> stopAfter;
        std::optional<std::string> failRequest;
        std::deque<OutFrame> frames;
        {
            std::lock_guard lock(s_.outMx);
            destroying = s_.destroying;
            hard = s_.hardStop;
            stopAfter = std::exchange(s_.stopAfter, std::nullopt);
            failRequest = std::move(s_.failRequest);
            s_.failRequest.reset();
            frames.swap(s_.outbox);
            s_.wake = false;
        }
        const auto now = s_.now();         // timeouts and grace periods (RpcConfig::now)
        if (stopAfter) stopDeadline_ = *stopAfter;
        if (now >= stopDeadline_) hard = true;
        const auto realNow = Clock::now();  // the exit drain's I/O bound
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
            if (exitCode_) exitSeen_ = realNow;
        }
        if (exitCode_ || phase_ == Phase::Terminated) {
            // P7: drain both streams to Closed/Error (one chunk each per turn) for at most
            // kIdleWaitMaxMs, so the last answer and the stderr tail are not lost to the reap.
            if (!exitCode_) {
                // terminate() returned without a code: report what there is once drained.
                if (exitSeen_ == Clock::time_point{}) exitSeen_ = realNow;
            }
            const bool drained = outClosed_ && errClosed_;
            if (drained || realNow - exitSeen_ >= std::chrono::milliseconds(RpcConnection::kIdleWaitMaxMs)) {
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

    // A frame made on this thread (our answers, cancels for timeouts, exit). It obeys the outbox
    // cap as the UI's frames do: past it the connection fails (P9d). False then.
    bool queueOwn(const Json& message) { return queueOwnFrame(frameOf(message)); }
    bool queueOwnFrame(std::string bytes) {
        const std::size_t size = bytes.size();
        if (s_.outboxBytes.load(std::memory_order_relaxed) + size > s_.outboxCap) {
            fail(std::string(Core::kOutboxFull));
            return false;
        }
        writeQ_.push_back({std::move(bytes)});
        raiseMax(s_.outboxPeak, s_.outboxBytes.fetch_add(size, std::memory_order_relaxed) + size);
        s_.sent.fetch_add(1, std::memory_order_relaxed);
        return true;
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
        // Nothing is written or closed once the input is closed (a backend may report each such
        // call as an error).
        if (!inputDead_ && !inputClosed_ && between) {
            Json exit = envelope();
            exit.set("method", "exit");
            const std::string bytes = frameOf(exit);
            (void)t_.write(std::as_bytes(std::span(bytes.data(), bytes.size())));
        }
        if (!inputClosed_) t_.closeInput();
        inputClosed_ = true;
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
        bodyBytes_ = body.size();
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

    // A signatureHelp result with at most kMaxSignatures signatures and kMaxSignatureParameters
    // parameters in each (the rest counted truncated); the result itself when within both.
    Json cappedSignatureHelp(const Json& result) {
        const Json::Array& all = result["signatures"].asArray();
        const std::size_t keep = std::min(all.size(), RpcConnection::kMaxSignatures);
        const auto over = [](const Json& sig) {
            return sig["parameters"].asArray().size() > RpcConnection::kMaxSignatureParameters;
        };
        if (all.size() == keep && std::none_of(all.begin(), all.end(), over)) return result;
        s_.truncated.fetch_add(all.size() - keep, std::memory_order_relaxed);
        Json::Array sigs;
        sigs.reserve(keep);
        constexpr std::size_t kParameters = RpcConnection::kMaxSignatureParameters;
        for (std::size_t k = 0; k < keep; ++k)
            sigs.push_back(over(all[k]) ? truncatedCopy(all[k], "parameters", kParameters, false) : all[k]);
        Json::Object members;
        members.reserve(result.size() + 1);
        for (const auto& [key, value] : result.asObject())
            if (key != "signatures") members.emplace_back(key, value);
        members.emplace_back("signatures", Json(std::move(sigs)));
        return Json(std::move(members));
    }

    void notification(const Json& msg, std::string method) {
        InMsg m;
        m.kind = InKind::Notification;
        m.bytes = bodyBytes_;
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
    const Json* section(std::string_view path) const {
        const Json* cur = &s_.config.settings;
        while (cur && !path.empty()) {
            const std::size_t dot = path.find('.');
            cur = cur->find(path.substr(0, dot));
            path = dot == std::string_view::npos ? std::string_view{} : path.substr(dot + 1);
        }
        return cur;
    }

    // The workspace/configuration answer, written straight into its frame so a small request
    // cannot make an answer past the outbox room (a 6 KB request of empty sections against large
    // settings would otherwise amplify without bound): past the room the connection fails, as
    // for any frame past the cap. False then.
    bool answerConfiguration(const Json& msg) {
        const std::size_t used = s_.outboxBytes.load(std::memory_order_relaxed);
        const std::size_t room = s_.outboxCap > used ? s_.outboxCap - used : 0;
        std::string body = R"({"jsonrpc":"2.0","id":)";
        msg["id"].dumpTo(body);
        body += R"(,"result":[)";
        bool first = true;
        for (const Json& item : msg["params"]["items"].asArray()) {
            if (!first) body += ',';
            first = false;
            if (const Json* value = section(item["section"].asString())) {
                value->dumpTo(body);
            } else {
                body += "null";
            }
            if (body.size() > room) {
                fail(std::string(Core::kOutboxFull));
                return false;
            }
        }
        body += "]}";
        std::string bytes = "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
        bytes += body;
        return queueOwnFrame(std::move(bytes));
    }

    // Answered here, from the configuration copied at start; then shown to the UI.
    void serverRequest(const Json& msg, std::string method) {
        const Json& params = msg["params"];
        Json reply = envelope();
        reply.set("id", msg["id"]);
        if (method == "workspace/configuration") {
            if (!answerConfiguration(msg)) return;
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
        if (method != "workspace/configuration" && !queueOwn(reply)) return;

        if (method == "window/showMessageRequest") {
            InMsg shown;
            shown.kind = InKind::Notification;
            shown.method = "window/showMessage";
            shown.value = params;
            shown.bytes = bodyBytes_;
            s_.deliver(std::move(shown));
        }
        InMsg m;
        m.kind = InKind::ServerRequest;
        m.method = std::move(method);
        m.value = params;
        m.bytes = bodyBytes_;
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
        m.bytes = bodyBytes_;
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
            } else if (method == "textDocument/signatureHelp") {
                m.value = cappedSignatureHelp(result);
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
            if (!queueOwn(cancel)) return;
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
            if (!queueOwn(exit)) return;
            phase_ = Phase::ExitQueued;
            phaseDeadline_ = deadlineAfter(now, s_.config.exitGraceSeconds);
            if (phaseDeadline_ == Clock::time_point::max()) phaseDeadline_ = now;
            write();
        }
        if (phase_ == Phase::ExitQueued) {
            if ((writeQ_.empty() || inputDead_) && !inputClosed_) {
                t_.closeInput();
                inputClosed_ = true;
                inputDead_ = true;  // later frames (our answers, cancels) are dropped, not written
                dropWrites();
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
        failCore(s_, std::move(reason));
    }

    Core& s_;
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
    std::size_t bodyBytes_ = 0;  // the size of the body being handled (InMsg::bytes)
    bool outClosed_ = false;
    bool errClosed_ = false;
    bool inputDead_ = false;
    bool inputClosed_ = false;
    bool stoppedNow_ = false;
    bool failed_ = false;
    std::optional<int> exitCode_;
    Clock::time_point exitSeen_{};
    Phase phase_ = Phase::Running;
    Clock::time_point stopDeadline_ = Clock::time_point::max();  // stopAfter()
    Clock::time_point phaseDeadline_{};
    int backoffMs_ = RpcConnection::kIdleWaitMinMs;
};

}  // namespace

std::uint64_t drainJobsRun() {
    return gDrainJobsRun.load(std::memory_order_relaxed);
}

std::uint64_t ioThreadsStarted() {
    return gIoThreadsStarted.load(std::memory_order_relaxed);
}

RpcConnection::RpcConnection(Context& ctx, std::unique_ptr<LspTransport> t, RpcConfig config, RpcHandlers handlers)
    : state_(std::make_shared<State>(std::make_shared<Core>(ctx, std::move(config)), std::move(handlers))) {
    Core& core = *state_->core;
    core.drainTarget = state_;
    if (!t) {
        // Failed from the start; the failed handler runs from the next update.
        core.ioDone.store(true);
        IoLoop::failCore(core, "no transport");
        return;
    }
    // The thread co-owns the Core and the end signal (either may outlive the connection if the
    // thread is detached) and owns the transport (destroyed on this thread, never the UI's). It
    // never touches the UI State.
    gIoThreadsStarted.fetch_add(1, std::memory_order_relaxed);
    thread_ = std::thread([io = state_->core, end = state_->end, transport = std::move(t)]() mutable {
        try {
            IoLoop loop(*io, *transport);
            loop.run();
        } catch (const std::exception& e) {
            IoLoop::failCore(*io, e.what());  // the loop's own construction failed (P4)
        } catch (...) {
            IoLoop::failCore(*io, std::string(IoLoop::kUnknownException));
        }
        io->ioDone.store(true);
        try {
            transport->terminate();
        } catch (...) {
        }
        try {
            // This thread is the library's own: the transport may free the backend's per-thread
            // state now (its last use of it), before it is destroyed here.
            transport->releaseThreadResources();
        } catch (...) {
        }
        transport.reset();
        {
            std::lock_guard lock(end->m);
            end->done = true;
        }
        end->cv.notify_all();
    });
}

RpcConnection::~RpcConnection() {
    State& s = *state_;
    Core& core = *s.core;
    s.closed = true;
    {
        // Closes the post gate: once this returns, the I/O thread never posts to the Context again
        // (a post in progress finishes first; post is non-blocking).
        std::lock_guard gate(core.postMx);
        core.postOpen = false;
    }
    {
        std::lock_guard lock(core.outMx);
        core.destroying = true;
        core.wake = true;
    }
    core.cv.notify_all();
    if (thread_.joinable()) {
        // One bound for everything the thread may still do: the loop's turn (a terminate() inside
        // it included), the final terminate and the transport's destructor (F7, review F1).
        const std::shared_ptr<ThreadEnd> end = s.end;
        const double seconds = core.config.terminateWaitSeconds;
        std::unique_lock lock(end->m);
        const auto pred = [&] { return end->done; };
        // Not positive (or NaN): do not wait at all; 1e9 s or more: wait without a bound.
        const bool done = !(seconds > 0) ? pred()
                          : seconds < 1e9
                              ? end->cv.wait_for(lock, std::chrono::duration<double>(seconds), pred)
                              : (end->cv.wait(lock, pred), true);
        lock.unlock();
        if (done) {
            thread_.join();
        } else {
            // The transport cannot be torn down now. The thread co-owns the Core and the
            // transport and never posts again (the gate is closed): never block the UI on it.
            thread_.detach();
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
    if (!s.core->push(std::move(f))) {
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
    s.core->push(OutFrame{frameOf(msg), OutKind::Message, 0, {}});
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
    if (s.core->push(OutFrame{frameOf(msg), OutKind::Cancel, id, {}})) s.core->cancelled.fetch_add(1, std::memory_order_relaxed);
}

void RpcConnection::stop(bool graceful) {
    State& s = *state_;
    if (s.finished || s.core->failedFlag.load() || s.core->ioDone.load()) return;
    if (graceful) {
        if (s.stopping) return;
        s.stopping = true;
        const std::int64_t id = s.nextId++;
        Json msg = envelope();
        msg.set("id", id);
        msg.set("method", "shutdown");
        s.core->push(OutFrame{frameOf(msg), OutKind::Shutdown, id, "shutdown"});
        return;
    }
    s.stopping = true;
    Core& core = *s.core;
    {
        std::lock_guard lock(core.outMx);
        core.hardStop = true;
        core.wake = true;
    }
    core.cv.notify_one();
}

void RpcConnection::stopAfter(double seconds) {
    State& s = *state_;
    if (s.finished || s.core->failedFlag.load() || s.core->ioDone.load()) return;
    Core& core = *s.core;
    // The deadline is taken now, on the caller's thread, so the clock's moves after this call
    // count (not only those after the I/O thread next wakes).
    Clock::time_point due = Clock::time_point::max();
    if (!(seconds < 0)) {
        const Clock::time_point now = core.now();
        due = deadlineAfter(now, seconds);
        if (due == Clock::time_point::max()) due = now;  // zero, NaN or no bound: at once
    }
    {
        std::lock_guard lock(core.outMx);
        core.stopAfter = due;
        core.wake = true;
    }
    core.cv.notify_one();
}

void RpcConnection::abandon() {
    State& s = *state_;
    if (s.abandoned) return;
    s.abandoned = true;
    const auto dropping = std::exchange(s.callbacks, {});  // destroyed here, on the UI thread
    if (s.finished || s.core->failedFlag.load() || s.core->ioDone.load()) return;
    s.stopping = true;
    Core& core = *s.core;
    {
        std::lock_guard lock(core.outMx);
        core.hardStop = true;
        core.wake = true;
    }
    core.cv.notify_one();
}

bool RpcConnection::failed() const {
    return state_->core->failedFlag.load();
}

std::string RpcConnection::errorOutput() const {
    const Core& core = *state_->core;
    std::lock_guard lock(core.errMx);
    return core.errTail;
}

RpcStats RpcConnection::stats() const {
    const Core& s = *state_->core;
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
    Core& core = *state_->core;
    const std::optional<std::string> path = uriToPath(uri);
    std::lock_guard lock(core.inMx);
    if (core.openUris.insert(std::move(uri)).second && path) ++core.openPaths[*path];
}

void RpcConnection::closeUri(const std::string& uri) {
    Core& core = *state_->core;
    const std::optional<std::string> path = uriToPath(uri);
    std::lock_guard lock(core.inMx);
    if (core.openUris.erase(uri) == 0 || !path) return;
    const auto it = core.openPaths.find(*path);
    if (it != core.openPaths.end() && --it->second <= 0) core.openPaths.erase(it);
}

}  // namespace wb::code::detail
