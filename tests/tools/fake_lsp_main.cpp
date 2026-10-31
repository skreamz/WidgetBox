// widgetbox_fake_lsp: FakeLspServer (tests/code/fake_lsp_server.hpp) speaking LSP over stdio, for
// the end-to-end tests through real child processes (tests/code_sdl3). Its main is here, under the
// unglobbed tests/tools, because tests/code already has a main.
//
// Options: --encoding utf-8|utf-16, --sync N, --mode NAME (FakeLspServer's modes), --flood N,
// --delay MS, --snippet; and the test child's flags (tests/common/test_child.hpp: --echo, --exit N,
// --stderr N, --env NAME, --has-file NAME, --hang), which take over when given.
//
// Never blocked waiting for more than one frame (P14): the main thread reads one frame at a time
// (getc up to "\r\n\r\n", then fread of exactly Content-Length bytes) and hands it to the server;
// what the server writes goes to a writer thread, which writes it and flushes after each message.
// So a full stdout (a client not reading yet) never stops this process reading its stdin, and a
// client that stops reading our output never stops us consuming its input.
//
// What the in-process fake writes from poll() is written inline after the frame that caused it: a
// held reply (--delay) is a sleep before the write, so in this executable a held reply cannot be
// cancelled early (no Task 7 case relies on that). Server requests and floods after `initialized`
// are written when it arrives. In flood mode `initialized` is held back until the first didOpen,
// so the flood publishes for the first opened uri (the client opens documents only after
// `initialized`).

#include <chrono>
#include <charconv>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <optional>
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

// Writes queued chunks to stdout or stderr on its own thread, flushing after each.
class Writer {
public:
    Writer() : thread_([this] { run(); }) {}
    ~Writer() { finish(); }
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;

    void out(std::string bytes) { push(std::move(bytes), false); }
    void err(std::string bytes) { push(std::move(bytes), true); }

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
    struct Chunk {
        std::string bytes;
        bool err = false;
    };

    void push(std::string bytes, bool toErr) {
        if (bytes.empty()) return;
        {
            std::lock_guard lock(m_);
            queue_.push_back({std::move(bytes), toErr});
        }
        cv_.notify_all();
    }

    void run() {
        for (;;) {
            Chunk c;
            {
                std::unique_lock lock(m_);
                cv_.wait(lock, [&] { return done_ || !queue_.empty(); });
                if (queue_.empty()) return;  // done and drained
                c = std::move(queue_.front());
                queue_.pop_front();
            }
            std::FILE* f = c.err ? stderr : stdout;
            std::fwrite(c.bytes.data(), 1, c.bytes.size(), f);
            std::fflush(f);
        }
    }

    std::mutex m_;
    std::condition_variable cv_;
    std::deque<Chunk> queue_;
    bool done_ = false;
    std::thread thread_;
};

// One frame from stdin (its header and body, as received), or nothing at end of input.
std::optional<std::string> readFrame() {
    std::string frame;
    for (;;) {
        const int c = std::getc(stdin);
        if (c == EOF) return std::nullopt;
        frame += static_cast<char>(c);
        if (frame.size() >= 4 && frame.compare(frame.size() - 4, 4, "\r\n\r\n") == 0) break;
    }
    std::size_t length = 0;
    const std::size_t at = frame.find("Content-Length: ");
    if (at != std::string::npos) {
        const char* first = frame.data() + at + 16;
        const auto [ptr, ec] = std::from_chars(first, frame.data() + frame.size(), length);
        (void)ptr;
        if (ec != std::errc{}) length = 0;  // the server rejects the header itself
    }
    const std::size_t headerSize = frame.size();
    frame.resize(headerSize + length);
    std::size_t got = 0;
    while (got < length) {
        const std::size_t n = std::fread(frame.data() + headerSize + got, 1, length - got, stdin);
        if (n == 0) return std::nullopt;  // end of input inside a body
        got += n;
    }
    return frame;
}

std::string_view bodyOf(std::string_view frame) {
    const std::size_t end = frame.find("\r\n\r\n");
    return end == std::string_view::npos ? std::string_view{} : frame.substr(end + 4);
}

[[noreturn]] void waitForKill() {
    for (;;) std::this_thread::sleep_for(std::chrono::hours(1));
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
    const bool flood = o.mode == "flood";
    FakeLspServer server(std::move(o));
    Writer writer;
    std::string heldInitialized;  // flood mode: `initialized`, until the first didOpen
    bool opened = false;

    const auto feed = [&](const std::string& frame) {
        const auto message = wb::code::parseJson(bodyOf(frame));
        const std::string method = message ? std::string((*message)["method"].asString()) : std::string();
        const bool request = message && message->find("id") && !method.empty();
        std::string out = server.receive(frame);
        // A held reply: the delay is a sleep before its write.
        if (request && delayMs > 0 && method != "initialize" && method != "shutdown")
            std::this_thread::sleep_for(std::chrono::milliseconds(delayMs));
        out += server.poll(std::chrono::steady_clock::now());
        writer.err(server.errorOutput());
        writer.out(std::move(out));
    };

    for (;;) {
        if (server.exited()) break;
        if (!server.reading()) waitForKill();  // "stop-reading": our input fills up
        std::optional<std::string> frame = readFrame();
        if (!frame) {
            server.endOfInput();
            writer.err(server.errorOutput());
            if (server.exited()) break;
            waitForKill();  // "ignore-shutdown" ignores the end of its input too
        }
        if (flood && !opened) {
            const auto message = wb::code::parseJson(bodyOf(*frame));
            const std::string_view method = message ? (*message)["method"].asString() : std::string_view();
            if (method == "initialized") {
                heldInitialized = std::move(*frame);
                continue;
            }
            if (method == "textDocument/didOpen") {
                opened = true;
                feed(*frame);
                if (!heldInitialized.empty()) feed(std::exchange(heldInitialized, {}));
                continue;
            }
        }
        feed(*frame);
    }
    writer.finish();
    return server.exitCode();
}
