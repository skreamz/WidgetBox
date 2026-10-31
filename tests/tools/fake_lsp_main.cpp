// widgetbox_fake_lsp: FakeLspServer (tests/code/fake_lsp_server.hpp) speaking LSP over stdio, for
// the end-to-end tests through real child processes (tests/code_sdl3). Its main is here, under the
// unglobbed tests/tools, because tests/code already has a main.
//
// Options: --encoding utf-8|utf-16, --sync N, --mode NAME (FakeLspServer's modes), --flood N,
// --delay MS, --snippet; and the test child's flags (tests/common/test_child.hpp: --echo, --exit N,
// --stderr N, --env NAME, --has-file NAME, --hang), which take over when given.
//
// Never blocked waiting for more than one frame (P14): the main thread reads one frame at a time
// (getc up to "\r\n\r\n", then fread of exactly Content-Length bytes) and hands it to the server.
// What the server writes goes to two writer threads, one for stdout and one for stderr, each
// writing and flushing its chunks in order. So a full pipe in one direction never blocks another:
// an unread stdout never stops this process reading its stdin, an unread stderr never stalls
// stdout, and a client that stops reading our output never stops us consuming its input. The
// writers' queues are unbounded (a test tool: with stdout unread they grow with the input).
//
// What the in-process fake writes from poll() is written inline after the frame that caused it: a
// held reply (--delay) is a sleep before its write, so in this executable a held reply cannot be
// cancelled early (no Task 7 case relies on that). Server requests and floods are written when the
// frame that releases them arrives (`initialized`, or for a flood the first didOpen).
//
// A Content-Length that does not parse, is missing or exceeds kMaxFrameBytes (64 MiB) is a
// framing error: exit 2, nothing allocated for the body.
//
// Modes that outlive their input ("ignore-shutdown" after the end of input, "stop-reading" once it
// stops reading) wait to be killed, but at most kOrphanWaitSeconds (60 s): a test process that dies
// before its client kills us (a crash, ctest's TIMEOUT) never leaves this process running for
// longer. They then exit with kOrphanExitCode (7), which tells a client's kill apart from that.

#include <chrono>
#include <charconv>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include "fake_lsp_server.hpp"
#include "test_child.hpp"

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace {

using wb::code::test::FakeLspServer;

constexpr std::size_t kMaxFrameBytes = std::size_t{64} << 20;
constexpr int kOrphanWaitSeconds = 60;
constexpr int kOrphanExitCode = 7;

// Writes queued chunks to one stream on its own thread, flushing after each.
class Writer {
public:
    explicit Writer(std::FILE* stream) : stream_(stream), thread_([this] { run(); }) {}
    ~Writer() { finish(); }
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;

    void write(std::string bytes) {
        if (bytes.empty()) return;
        {
            std::lock_guard lock(m_);
            queue_.push_back(std::move(bytes));
        }
        cv_.notify_all();
    }

    // Writes everything queued, then ends the thread.
    void finish() {
        {
            std::lock_guard lock(m_);
            done_ = true;
        }
        cv_.notify_all();
        if (thread_.joinable()) thread_.join();
    }

private:
    void run() {
        for (;;) {
            std::string chunk;
            {
                std::unique_lock lock(m_);
                cv_.wait(lock, [&] { return done_ || !queue_.empty(); });
                if (queue_.empty()) return;  // done and drained
                chunk = std::move(queue_.front());
                queue_.pop_front();
            }
            std::fwrite(chunk.data(), 1, chunk.size(), stream_);
            std::fflush(stream_);
        }
    }

    std::FILE* stream_;
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<std::string> queue_;
    bool done_ = false;
    std::thread thread_;
};

struct Frame {
    enum class Status : std::uint8_t { Ok, End, Bad } status = Status::End;
    std::string bytes;  // header and body, as received
};

// One frame from stdin: Ok, End (end of input), or Bad (a framing error).
Frame readFrame() {
    Frame frame;
    std::string& bytes = frame.bytes;
    for (;;) {
        const int c = std::getc(stdin);
        if (c == EOF) return frame;
        bytes += static_cast<char>(c);
        if (bytes.size() >= 4 && bytes.compare(bytes.size() - 4, 4, "\r\n\r\n") == 0) break;
        if (bytes.size() > 4096) {  // no header is that long
            frame.status = Frame::Status::Bad;
            return frame;
        }
    }
    frame.status = Frame::Status::Bad;
    const std::size_t at = bytes.find("Content-Length: ");
    if (at == std::string::npos) return frame;
    const char* first = bytes.data() + at + 16;
    const char* last = bytes.data() + bytes.size();
    std::uint64_t length = 0;
    const auto [ptr, ec] = std::from_chars(first, last, length);
    if (ec != std::errc{} || ptr == first || *ptr != '\r' || length > kMaxFrameBytes) return frame;
    const std::size_t headerSize = bytes.size();
    const auto n = static_cast<std::size_t>(length);
    bytes.resize(headerSize + n);
    for (std::size_t got = 0; got < n;) {
        const std::size_t r = std::fread(bytes.data() + headerSize + got, 1, n - got, stdin);
        if (r == 0) {  // end of input inside a body
            frame.status = Frame::Status::End;
            return frame;
        }
        got += r;
    }
    frame.status = Frame::Status::Ok;
    return frame;
}

std::string_view bodyOf(std::string_view frame) {
    const std::size_t end = frame.find("\r\n\r\n");
    return end == std::string_view::npos ? std::string_view{} : frame.substr(end + 4);
}

// Waits to be killed, at most kOrphanWaitSeconds, then exits without unwinding (a writer may be
// blocked on a pipe nobody reads).
[[noreturn]] void waitForKill() {
    std::this_thread::sleep_for(std::chrono::seconds(kOrphanWaitSeconds));
    std::_Exit(kOrphanExitCode);
}

}  // namespace

int main(int argc, char** argv) {
    if (const int code = runChildMode(argc, argv); code >= 0) return code;
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stderr), _O_BINARY);
#endif
    FakeLspServer::Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string_view a = argv[i];
        const bool more = i + 1 < argc;
        if (a == "--encoding" && more) {
            o.encoding = argv[++i];
        } else if (a == "--sync" && more) {
            o.sync = std::atoi(argv[++i]);
        } else if (a == "--mode" && more) {
            o.mode = argv[++i];
        } else if (a == "--flood" && more) {
            o.floodCount = static_cast<std::size_t>(std::strtoull(argv[++i], nullptr, 10));
        } else if (a == "--delay" && more) {
            o.replyDelayMs = std::atoi(argv[++i]);
        } else if (a == "--snippet") {
            o.snippetItem = true;
        } else {
            std::fprintf(stderr, "widgetbox_fake_lsp: unknown option %s\n", argv[i]);
            return 2;
        }
    }
    const int delayMs = o.replyDelayMs;
    FakeLspServer server(std::move(o));
    Writer out(stdout);
    Writer err(stderr);

    for (;;) {
        if (server.exited()) break;
        if (!server.reading()) waitForKill();  // "stop-reading": our input fills up
        Frame frame = readFrame();
        if (frame.status == Frame::Status::Bad) {
            err.write("widgetbox_fake_lsp: bad frame header\n");
            out.finish();
            err.finish();
            return 2;
        }
        if (frame.status == Frame::Status::End) {
            server.endOfInput();
            err.write(server.errorOutput());
            if (server.exited()) break;
            waitForKill();  // "ignore-shutdown" ignores the end of its input too
        }
        const auto message = wb::code::parseJson(bodyOf(frame.bytes));
        const std::string method = message ? std::string((*message)["method"].asString()) : std::string();
        const bool request = message && message->find("id") && !method.empty();
        std::string written = server.receive(frame.bytes);
        // A held reply: the delay is a sleep before its write.
        if (request && delayMs > 0 && method != "initialize" && method != "shutdown")
            std::this_thread::sleep_for(std::chrono::milliseconds(delayMs));
        written += server.poll(std::chrono::steady_clock::now());
        err.write(server.errorOutput());
        out.write(std::move(written));
    }
    out.finish();
    err.finish();
    return server.exitCode();
}
