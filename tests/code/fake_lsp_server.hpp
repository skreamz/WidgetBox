#pragma once
// A scriptable language server for the LSP tests. It speaks LSP frames: receive() takes the
// client's bytes and returns the bytes it writes back; poll() returns what it writes on its own
// (held replies that came due, scripted messages, floods). Single-threaded: FakeTransport runs it
// on its own thread under a mutex, and tests reach it only through FakeTransport::withServer.
//
// Behaviour (Options::mode "normal"): `initialize` is answered with capabilities from the
// options; it keeps a mirror per uri through didOpen, didChange (ranges in its encoding) and
// didClose, and after each didOpen and didChange publishes one Warning "bad word" on each `bad`
// of that document with its version (other modes keep the mirror but publish nothing); after
// `initialized` the server sends a workspace/configuration request for configurationSection and
// a window/logMessage; `shutdown` is answered with null; `exit` exits (code 0 after shutdown,
// else 1); end of input exits likewise. A request other than
// initialize and shutdown is held when replyDelayMs > 0 (tests use 60000: a hold, answered only
// by its $/cancelRequest, with error -32800). Feature answers come from the mirror of the
// request's uri, positions in the options' encoding: `completion` is a CompletionList (not
// incomplete) of the words starting with the identifier before the position, each with a
// textEdit over that identifier (kind 6), plus `snip` (insertTextFormat 2, "snip(${1:x})$0") when
// snippetItem and it matches, plus completionCount generated items w00000, w00001, ... (always,
// with an insertText only); `hover` is markdown "**<word>**\n```lua\nlocal <word>\n```" for the
// word at the position (null off a word); `signatureHelp` is "fn(int a, int b)" with the [3,8]
// and [10,15] label offsets and activeParameter the commas since the last '(' on the line (null
// without one); `definition` is the first whole-word occurrence of the word in that uri, or,
// with definitionUri, a location there (line 1, characters 4-9); `formatting` is an edit
// removing each line's trailing spaces and tabs; anything else is answered with null.
// Modes: "crash-on-initialize" (writes "starting" and "boom" to stderr and exits with code 3
// when initialize arrives), "crash-on-completion" (exits with code 4 at a completion request),
// "hang" (records, answers nothing), "ignore-shutdown" (ignores shutdown, exit and end of
// input), "flood" (floodCount window/logMessage notifications and, after every tenth,
// a publishDiagnostics with version i / 10 + 1 for the first uri opened with didOpen, all
// written once both `initialized` and that didOpen arrived, in whichever order: a client that
// opens no document gets no flood),
// "malformed-json" (each hover request gets a body `{"jsonrpc":` framed with its true length,
// then a normal answer), "malformed-header" (`Content-Length: abc` after `initialized`),
// "oversize" (a publishDiagnostics of about 2 MB after `initialized`), "stderr-flood"
// (stderrFlood() written to stderr after `initialized`), "stop-reading" (stops consuming input
// after `initialized`).

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "widgetbox/code/json.hpp"

namespace wb::code::test {

class FakeLspServer {
public:
    struct Options {
        std::string encoding = "utf-16";
        int sync = 2;
        bool openClose = true;
        std::string completionTriggers = ".";
        std::vector<std::string> words{"alpha", "beta", "gamma", "alphabet"};
        bool snippetItem = false;
        std::string mode = "normal";
        int replyDelayMs = 0;
        std::size_t floodCount = 0;
        std::size_t maxMessageBytes = 0;
        std::size_t completionCount = 0;
        std::string definitionUri;
        std::string configurationSection = "python.analysis";
    };

    explicit FakeLspServer(Options o);

    // Feeds the client's bytes; returns the bytes written in reply.
    std::string receive(std::string_view bytes);
    // Returns what the server writes on its own by `now` (held replies, scripted messages, floods).
    std::string poll(std::chrono::steady_clock::time_point now);
    // Queues a message the next poll() frames and writes (FakeTransport::sendFromServer).
    void inject(Json message);
    // Queues raw bytes the next poll() writes as they are (malformed frames).
    void injectRaw(std::string bytes);
    // The client closed our input.
    void endOfInput();

    bool exited() const { return exited_; }
    int exitCode() const { return exitCode_; }
    // False once "stop-reading" stopped consuming input.
    bool reading() const { return !stoppedReading_; }
    // The stderr bytes written since the last call.
    std::string errorOutput();

    // Text per open uri (didOpen sets it, didChange applies its changes in the options' encoding,
    // didClose drops it).
    const std::map<std::string, std::string>& mirror() const { return mirror_; }
    // The method of every message received, in order (responses record "").
    const std::vector<std::string>& methods() const { return methods_; }
    // Every message received, in order.
    const std::vector<Json>& messages() const { return messages_; }
    const Options& options() const { return opt_; }

    // "Content-Length: N\r\n\r\n" + the compact JSON.
    static std::string frame(const Json& message);
    // The bytes "stderr-flood" writes (1 MiB, ending with a distinctive line).
    static std::string stderrFlood();
    // The id of the workspace/configuration request sent after `initialized`.
    static constexpr std::int64_t kConfigurationRequestId = 1000;

private:
    void handle(const Json& message, std::string& out);
    void answer(const Json& request, std::string& out);
    // The result of a feature request (completion, hover, signatureHelp, definition, formatting)
    // from the mirror of its uri; null for anything else.
    Json featureAnswer(const std::string& method, const Json& params) const;
    void afterInitialized(std::string& out);
    // Mode "flood": the whole flood for firstOpenUri_.
    void flood(std::string& out);
    void exitNow(int code);
    // Applies one didChange content change (ranged in the options' encoding, or the full text).
    void applyChange(std::string& text, const Json& change) const;
    // Mode "normal": one Warning "bad word" (source "fake") on each `bad` of the uri's mirror,
    // published with the uri's version.
    void publishBadWords(const std::string& uri, std::string& out) const;

    struct Held {
        std::chrono::steady_clock::time_point due;
        Json request;
    };

    Options opt_;
    std::string in_;
    std::string out_;  // written by poll(): injected messages and anything produced outside receive
    std::string err_;
    std::vector<std::string> injected_;  // framed
    std::vector<Held> held_;
    std::map<std::string, std::string> mirror_;
    std::map<std::string, std::int64_t> versions_;
    std::string firstOpenUri_;
    bool initialized_ = false;
    bool flooded_ = false;
    std::vector<std::string> methods_;
    std::vector<Json> messages_;
    bool shutdown_ = false;
    bool exited_ = false;
    int exitCode_ = 0;
    bool stoppedReading_ = false;
};

}  // namespace wb::code::test
