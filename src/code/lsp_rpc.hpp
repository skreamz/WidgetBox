#pragma once
// The JSON-RPC connection of the LSP client (internal; design section 9). One I/O thread per
// connection owns the transport; the UI thread owns every callback and handler.
//
// Threads and ownership:
// - The UI thread (the Context's) constructs the connection and makes every public call. The I/O
//   thread alone calls the transport, and it also destroys it.
// - The state both threads touch (outbox, inbox, counters, the stderr tail, the configuration) is
//   a Core the I/O thread co-owns; it holds no UI object. Handlers and reply callbacks live in
//   the UI-only State, so whatever they capture (a Reply, a DocumentInfo, a TextDocument) is
//   created, run and destroyed on the UI thread. The I/O thread keeps {id, method, deadline} per
//   pending request; a timeout comes back to the UI as an inbox entry and the UI erases the
//   callback without running it.
// - The two threads meet only in the outbox (UI -> I/O: serialised std::string frames; JSON is
//   dumped on the UI thread), the inbox (I/O -> UI: parsed Json by move, drained by posted jobs)
//   and the configuration, copied before the thread starts and never changed.
// - The I/O thread posts drain jobs to the Context with Context::post (the wake hook runs on the
//   I/O thread), behind a gate the destructor closes. A posted job holds only a weak_ptr to the
//   UI state, copied from an immutable member; the I/O thread never creates, locks or destroys a
//   strong reference to it.
// - Destruction never waits on the server for long: the destructor closes the post gate, asks
//   the loop to stop, and waits in total at most RpcConfig::terminateWaitSeconds for the thread
//   (loop, terminate and the transport's destructor) to finish; past that it detaches the
//   thread, which from then on touches only the Core and the transport it co-owns (never the
//   Context). A transport whose teardown blocks (a child stuck in the kernel) therefore never
//   blocks the UI thread for longer than that bound.
// - Lifetime: destroy the connection before its Context. The destructor ends the I/O thread's
//   posting before it returns, and posted jobs that run later (or are dropped by ~Context) do
//   nothing. Destroying the Context first is undefined: the I/O thread may post into it.
//
// Every handler and callback runs from a drain job on the UI thread, inside Context::update. A
// handler may throw (the exception leaves through ctx.update; the message was consumed and the
// rest are delivered by later updates) and may destroy the connection (the drain stops).

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

#include "widgetbox/code/code_editor.hpp"
#include "widgetbox/code/json.hpp"
#include "widgetbox/code/lsp_transport.hpp"
#include "widgetbox/context.hpp"

namespace wb::code::detail {

struct RpcConfig {
    // Answers workspace/configuration (looked up by each item's dot-path section).
    Json settings;
    // workspace/workspaceFolders answers [{uri, name}] with it, or null when empty.
    std::string rootUri;
    // Frames over this are a fatal framing error; the outbox holds at most twice this.
    std::size_t maxMessageBytes = std::size_t{64} << 20;
    double requestTimeoutSeconds = 30;
    // The timeout of a request named "initialize". Passing it fails the connection.
    double initializeTimeoutSeconds = 20;
    // stop(true): exit follows shutdown's answer or this grace; terminate follows exit by
    // exitGraceSeconds. Defaults equal kShutdownGraceSeconds and kExitGraceSeconds.
    double shutdownGraceSeconds = 2;
    double exitGraceSeconds = 1;
    // The destructor's total wait for the I/O thread before it detaches it. Default equals
    // RpcConnection::kTerminateWaitSeconds; tests shorten it. Zero, negative or NaN: no wait (detach
    // at once unless the thread already ended); 1e9 or more: no bound.
    double terminateWaitSeconds = 5;
    // The clock of every timeout and grace period above (called on the I/O thread, so it must be
    // thread-safe, and it may outlive the connection on a detached thread). Empty: steady_clock.
    std::function<std::chrono::steady_clock::time_point()> now;
};

// A response: `value` holds the result when ok, else the error object.
struct RpcResult {
    bool ok = false;
    Json value;
};

// All called from drain jobs on the UI thread. Empty handlers are skipped.
struct RpcHandlers {
    std::function<void(std::string_view method, const Json& params)> notification;
    // A server request, after the I/O thread answered it (informational).
    // window/showMessageRequest is also delivered as a window/showMessage notification.
    std::function<void(std::string_view method, const Json& params)> serverRequest;
    // The connection failed (framing error, outbox overflow, initialize timeout, an exception on
    // the I/O thread). The transport is terminated and pending callbacks are dropped. Final.
    std::function<void(std::string reason)> failed;
    // A request timed out (requestTimeoutSeconds): its callback was dropped without running and
    // $/cancelRequest was sent.
    std::function<void(std::int64_t id)> timedOut;
    // The server exited (after stop(), or by itself); nullopt when no code was available.
    // Pending callbacks are dropped. Final.
    std::function<void(std::optional<int> code)> exited;
};

// A snapshot (the I/O counters are relaxed atomics).
struct RpcStats {
    std::uint64_t sent = 0;         // messages queued for the server (ours and our answers)
    std::uint64_t received = 0;     // framed messages read (malformed ones included)
    std::uint64_t malformed = 0;    // bodies that did not parse or were not objects (skipped)
    std::uint64_t dropped = 0;      // notifications dropped past the inbox capacity (count or bytes)
    std::uint64_t coalesced = 0;    // publishDiagnostics replaced by a later one for its uri
    std::uint64_t truncated = 0;    // diagnostics, completion items, signatures, parameters cut
    std::uint64_t cancelled = 0;    // $/cancelRequest sent (cancel() and timeouts)
    std::uint64_t lateAnswers = 0;  // answers to cancelled, timed-out or already answered ids
    std::uint64_t unknownIds = 0;   // answers to ids never issued
    std::uint64_t drainJobs = 0;    // drain-job bodies run
    std::size_t outboxBytes = 0;       // bytes queued and not yet taken by the transport
    std::size_t outboxPeakBytes = 0;   // the most outboxBytes ever was
    std::size_t inboxPeakMessages = 0; // the most messages the inbox ever held
};

class RpcConnection {
public:
    static constexpr std::size_t kMaxHeaderBytes = 8192;
    static constexpr std::size_t kMaxMessageBytes = std::size_t{64} << 20;
    static constexpr std::size_t kReadChunk = std::size_t{64} << 10;
    static constexpr std::size_t kStderrKeepBytes = std::size_t{64} << 10;
    static constexpr int kIdleWaitMinMs = 1;
    static constexpr int kIdleWaitMaxMs = 16;
    static constexpr std::size_t kDrainMessagesPerUpdate = 64;
    static constexpr std::size_t kMaxInboxMessages = 10000;
    static constexpr std::size_t kMaxDiagnosticsPerPublish = 10000;
    static constexpr std::size_t kMaxCompletionItems = CodeEditor::kMaxCompletionItems;
    // A signatureHelp answer keeps at most kMaxSignatures signatures and kMaxSignatureParameters
    // parameters in each (cut on the I/O thread, counted truncated).
    static constexpr std::size_t kMaxSignatures = 100;
    static constexpr std::size_t kMaxSignatureParameters = 256;
    static constexpr double kRequestTimeoutSeconds = 30;
    static constexpr double kInitializeTimeoutSeconds = 20;
    static constexpr double kShutdownGraceSeconds = 2;
    static constexpr double kExitGraceSeconds = 1;
    // The default of RpcConfig::terminateWaitSeconds (a child that cannot be reaped never blocks
    // the UI longer).
    static constexpr double kTerminateWaitSeconds = 5;
    // The outbox bound: a push past it fails the connection ("server stopped reading its input").
    static constexpr std::size_t maxOutboxBytes(std::size_t maxMessageBytes) { return maxMessageBytes * 2; }
    static constexpr std::size_t kMaxOutboxBytes = kMaxMessageBytes * 2;  // with the default limit
    // The inbox's byte bound: past it (the queued bodies' sizes), notifications and server
    // requests are dropped as past kMaxInboxMessages; responses never are.
    static constexpr std::size_t maxInboxBytes(std::size_t maxMessageBytes) { return maxMessageBytes * 2; }

    // Starts the I/O thread. UI thread. A zero maxMessageBytes means kMaxMessageBytes. A null
    // transport makes a connection that has failed ("no transport"; the failed handler runs from
    // the next update).
    RpcConnection(Context& ctx, std::unique_ptr<LspTransport> t, RpcConfig config, RpcHandlers handlers);
    // Stops the I/O thread (exit if it fits, close input, terminate), never waiting on the server.
    // Callbacks never run afterwards and are destroyed here.
    ~RpcConnection();
    RpcConnection(const RpcConnection&) = delete;
    RpcConnection& operator=(const RpcConnection&) = delete;

    // Ids increase from 1. onReply runs from a drain job, at most once, never after cancel(), a
    // timeout, a failure or an exit. Returns 0 (and drops onReply) once the connection failed,
    // exited or is stopping.
    std::int64_t request(std::string method, Json params, std::function<void(RpcResult)> onReply);
    // Dropped once the connection failed, exited or is stopping.
    void notify(std::string method, Json params);
    // Sends $/cancelRequest and forgets the callback (a later answer is dropped, counted
    // lateAnswers). An unknown or answered id is ignored.
    void cancel(std::int64_t id);
    // graceful: shutdown, then exit and close input on its answer or after shutdownGraceSeconds,
    // then terminate after exitGraceSeconds more. Not graceful: exit if it fits now, close input,
    // terminate. Either way `exited` follows. Idempotent; a hard stop overrides a graceful one.
    void stop(bool graceful);
    // The UI gave up on the server (it failed by the client's own rules): drops every pending
    // callback now, delivers no more notifications, server requests or responses, and stops the
    // server as stop(false) does. The exited (or failed) handler still runs. Idempotent.
    void abandon();
    // A hard stop (as stop(false)) once `seconds` of the connection's clock have passed since
    // this call (the clock is read here, on the calling thread; zero, NaN or a non-finite bound:
    // at once); a negative value cancels a pending one. Unlike stop(), this sends nothing now
    // and leaves the connection open for requests meanwhile.
    void stopAfter(double seconds);
    // True once the connection failed (also before the failed handler ran).
    bool failed() const;
    // The tail of the server's stderr (at most kStderrKeepBytes).
    std::string errorOutput() const;
    RpcStats stats() const;
    // The open-uri set: past the inbox capacity, publishDiagnostics for these uris still queue,
    // and so do those whose uri names the same path (uriToPath: percent-decoded, the drive letter
    // in either case), as DocumentSync matches them.
    void openUri(std::string uri);
    void closeUri(const std::string& uri);

    struct Core;
    struct State;

private:
    std::shared_ptr<State> state_;
    std::thread thread_;
};

// Test hook (process-wide, relaxed): drain-job bodies that got past their weak_ptr check.
std::uint64_t drainJobsRun();
// Test hook (process-wide, relaxed): I/O threads started by connections.
std::uint64_t ioThreadsStarted();
// Test-only hook (this thread; the library never sets it): adjusts the RpcConfig of every
// LspClient started on this thread afterwards (an injected clock, a shorter destructor wait).
// Empty: none.
std::function<void(RpcConfig&)>& lspClientConfigHook();

}  // namespace wb::code::detail
