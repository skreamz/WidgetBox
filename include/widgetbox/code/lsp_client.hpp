#pragma once
/// @file
/// widgetbox::code: a Language Server Protocol client, as a LanguageService. It starts a language
/// server (a child process through a ProcessLauncher, or any LspTransport), runs one I/O thread
/// for it and posts every answer to the UI thread, so a CodeEditor that adds it gets the server's
/// completion, hover, signature help, definitions, formatting and diagnostics.
///
/// Desktop only: with WIDGETBOX_CODE_LSP off (forced on Android and iOS) this header is an error.
///
/// Lifetime: destroy the client before its Context, or let a CodeEditor own it (a CodeEditor
/// releases its services when its TextEdit is destroyed, which ~Context does while it tears down
/// its windows, before it drops its timers and posted jobs). Destroying a client after its Context
/// is undefined. Destruction never waits on the server for long: the server is told to exit, its
/// input is closed, it is killed, and a server that cannot be reaped at once is finished on the
/// I/O thread after the destructor returned.
///
/// Threads: every member is for the UI thread (the Context's). Signals are emitted from posted
/// jobs (Context::update), never from inside start(), shutdown() or another call; a handler may
/// throw (it leaves through Context::update) and may destroy the client.

#if !defined(WB_CODE_HAS_LSP) || !WB_CODE_HAS_LSP
#error "widgetbox/code/lsp_client.hpp needs the LSP client: configure with -DWIDGETBOX_CODE_LSP=ON (desktop only)"
#endif

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "widgetbox/code/json.hpp"
#include "widgetbox/code/language_service.hpp"
#include "widgetbox/code/lsp_transport.hpp"
#include "widgetbox/process.hpp"
#include "widgetbox/signal.hpp"

namespace wb {
class Context;
}

namespace wb::code {

/// @addtogroup editor
/// @{

/// What to start and how to talk to it. `command[0]` is the program (looked up on PATH);
/// `languageIds` empty serves every document; `rootPath` (an absolute path, or empty) is the
/// workspace root and the server's working directory; `environment` holds NAME=value entries added
/// to the client's; `settings` answers the server's workspace/configuration requests. A timeout of
/// zero or less (or NaN, or over 1e9 s) means no deadline; `maxMessageBytes` 0 means the default,
/// 64 MiB (a larger frame fails the client; the client's queued output is bounded by twice it, and
/// past twice it of queued server messages, its notifications are dropped).
struct LspServerConfig {
    std::string name{};
    std::vector<std::string> command{};
    std::vector<std::string> languageIds{};
    std::string rootPath{};
    std::vector<std::string> environment{};
    Json initializationOptions{}, settings{};
    double initializeTimeoutSeconds = 20, requestTimeoutSeconds = 30;
    std::size_t maxMessageBytes = std::size_t{64} << 20;
};

/// Starting: initialize was sent. Running: the server answered it; features are offered.
/// Stopping: shutdown() was called. Stopped: the server exited after shutdown(). Failed: see
/// LspClient::failure(). Stopped and Failed are final.
enum class LspState : std::uint8_t { Starting, Running, Stopping, Stopped, Failed };

/// LSP's MessageType (and numbering) of window/showMessage, window/showMessageRequest and
/// window/logMessage. Debug is LSP 3.18's; a missing type or one outside 1..5 is Log.
enum class LspMessageType : std::uint8_t { Error = 1, Warning, Info, Log, Debug };

/// Counters, as a snapshot.
struct LspStats {
    std::uint64_t sent = 0;         ///< messages queued for the server (the client's and its answers)
    std::uint64_t received = 0;     ///< messages read from it (malformed ones included)
    std::uint64_t malformed = 0;    ///< bodies that were not JSON objects (skipped)
    std::uint64_t dropped = 0;      ///< notifications dropped past the inbox capacity (count or bytes)
    std::uint64_t coalesced = 0;    ///< publishDiagnostics replaced by a later one for its uri
    std::uint64_t truncated = 0;    ///< diagnostics, completion items, signatures, parameters cut
    std::uint64_t cancelled = 0;    ///< $/cancelRequest sent
    std::uint64_t lateAnswers = 0;  ///< answers to cancelled or timed-out ids (dropped)
    std::uint64_t unknownIds = 0;   ///< answers to ids never issued (dropped)
    std::uint64_t stale = 0;        ///< diagnostics too old to map onto the document (dropped)
    std::uint64_t drainJobs = 0;    ///< posted jobs that delivered messages
    std::uint64_t itemsConverted = 0;    ///< completion items converted
    std::uint64_t syncUnitsScanned = 0;  ///< code units scanned to compute sync columns
};

/// A LanguageService that talks to a language server (see the file overview). start() makes one.
class LspClient final : public LanguageService, public std::enable_shared_from_this<LspClient> {
public:
    /// Launches ProcessSpec{config.command, workingDirectory = config.rootPath, config.environment,
    /// captureStderr = true} and sends initialize. Never throws for server trouble: a launch
    /// failure returns a client already Failed ("could not start '<program>': <error>"), whose
    /// stateChanged(Failed) follows from the next update.
    static std::shared_ptr<LspClient> start(Context& ctx, ProcessLauncher& launcher, LspServerConfig config);
    /// Over any transport (null: Failed, "no transport"). config.command is not used.
    static std::shared_ptr<LspClient> start(Context& ctx, std::unique_ptr<LspTransport> transport,
                                            LspServerConfig config);
    ~LspClient() override;
    LspClient(const LspClient&) = delete;
    LspClient& operator=(const LspClient&) = delete;

    LspState state() const;
    /// Why the client failed (empty unless Failed): the cause, then "; stderr: " and the server's
    /// last stderr line when it wrote one.
    const std::string& failure() const;
    /// The tail of the server's stderr (at most 64 KiB).
    std::string errorOutput() const;
    /// The initialize result's capabilities (null until Running).
    const Json& serverCapabilities() const;
    /// "utf-8" or "utf-16" (the default until the server chooses).
    std::string_view positionEncoding() const;
    /// Asks the server to shut down and exit: the state becomes Stopping at once and Stopped when
    /// the server has exited (it is killed after a grace period). While initialize is pending,
    /// shutdown is sent only after its answer (its timeout fails the client instead; with no
    /// initialize timeout, the server is killed after the shutdown grace, 2 s, and the client
    /// ends Stopped).
    /// stateChanged(Stopping) is emitted from the next update, never from inside this call.
    /// Nothing once Stopping, Stopped or Failed.
    void shutdown();
    LspStats stats() const;

    /// Emitted for every state, in order, from a posted job: Starting first (from the update after
    /// start), then each change. A launch failure emits only Failed. Once Failed, nothing else
    /// reaches the host from the server: no message, log or server answer (the requests still in
    /// flight are only answered empty, so the editor's rounds end).
    Signal<LspState> stateChanged;
    /// window/showMessage (and showMessageRequest): the message's type and text.
    Signal<LspMessageType, std::string_view> messageShown;
    /// window/logMessage: the message's type and text.
    Signal<LspMessageType, std::string_view> logged;
    /// Connects fn to stateChanged, messageShown and logged.
    ///@{
    LspClient& onStateChanged(std::function<void(LspState)> fn);
    LspClient& onMessageShown(std::function<void(LspMessageType, std::string_view)> fn);
    LspClient& onLogged(std::function<void(LspMessageType, std::string_view)> fn);
    ///@}

    /// LanguageService. features() is 0 until Running, then what the server offers (Diagnostics
    /// always); the trigger strings are the server's. handles() matches config.languageIds.
    /// Several CodeEditors on one document share the uri's didOpen and all show its diagnostics.
    /// A uri open on a different TextDocument (two TextEdits with their own documents under one
    /// uri) serves only the first: the other editor's open waits, with no sync, requests or
    /// diagnostics, until the first document's last editor closes it (and does not reopen it at
    /// once, as setText does); then the uri follows the waiting document (didClose, then didOpen),
    /// so editors that all switch to a new document stay served. didClose is sent when the uri's last editor closes it.
    /// Documents are synced as Decisions "Document sync" says: one didChange per update (on a
    /// 0-delay Context timer, or before a request) with the changes in order, in the server's
    /// position encoding; a reset or a missed change sends the whole text. When the client stops
    /// or fails, every open document's diagnostics are cleared.
    /// Features: each request flushes its document's changes first; its answer is converted on the
    /// UI thread and delivered through the Reply only while the client is Running and the reply is
    /// not stale. An error answer delivers an empty result (so a round shared with other services
    /// ends with theirs), except to completion and signature help while this client's earlier
    /// answer for the document shows (its list in the current session, its hint on that line):
    /// then nothing is delivered, so the list or hint stays, and the request stays in flight. A
    /// request the client cannot send (as for a waiting document) is answered empty at once; one
    /// in flight when the client fails, stops (from the update after shutdown()) or the request
    /// times out is answered empty then, so a round shared with other services ends and uses
    /// their answers. Completion keeps at most CodeEditor::kMaxCompletionItems items (larger
    /// answers are cut on the I/O thread and marked incomplete) and at most 100 additional edits
    /// per item (both counted in LspStats::truncated), and item ranges and additional edits only
    /// when the document is still at the request's revision; formatting edits for an older
    /// revision are dropped. Signature help keeps at most 100 signatures and 256 parameters per
    /// signature (cut on the I/O thread, counted in LspStats::truncated); each trigger list keeps
    /// at most 64 characters. Every Reply's on-stale callback sends $/cancelRequest for its
    /// request, so the requests made stale (superseded, ended sessions, moved carets, edits,
    /// a removed service, a destroyed editor) are cancelled. Signature help has no trigger in its
    /// Request: a server trigger character just before the position is sent as TriggerCharacter,
    /// else a retrigger (ContentChange, isRetrigger) while the last answer for the document
    /// showed something on the request's line, else Invoked. The client cannot see the hint
    /// close: after Escape, a new request on the same line still counts as a retrigger.
    std::string_view name() const override;
    unsigned features() const override;
    bool handles(const DocumentInfo& doc) const override;
    void open(const std::shared_ptr<const DocumentInfo>& doc, DiagnosticSink& sink) override;
    void close(const DocumentInfo& doc) override;
    std::string completionTriggers(const DocumentInfo& doc) const override;
    std::string signatureTriggers(const DocumentInfo& doc) const override;
    void complete(const CompletionRequest& request, Reply<CompletionResult> reply) override;
    void hover(const Request& request, Reply<std::optional<HoverInfo>> reply) override;
    void signatureHelp(const Request& request, Reply<std::optional<SignatureHelpInfo>> reply) override;
    void definition(const Request& request, Reply<std::vector<Location>> reply) override;
    void format(const Request& request, Reply<std::vector<TextReplace>> reply) override;

private:
    struct Impl;
    struct Ops;
    struct Token {
        explicit Token() = default;
    };

public:
    /// Use start().
    LspClient(Token, Context& ctx, LspServerConfig config);

private:
    std::unique_ptr<Impl> impl_;
};

/// @}

}  // namespace wb::code
