#pragma once
// An in-memory LspTransport: two byte queues and a server thread running a FakeLspServer (it takes
// the client's bytes, polls the server every millisecond or when woken, and queues what the
// server writes). Its own thread, so TSan sees the same concurrency as a real child process.
//
// Tests never hold references into the server: withServer(f) runs f(server) under the server
// mutex and returns what f returns (return copies). The LspTransport calls are the connection's
// (its I/O thread); withServer, sendFromServer, terminated and terminatedFlag are thread-safe.
// The connection destroys its transport on its I/O thread, possibly before the test ends, so a
// test takes link() before moving the transport in: the link shares the server state (not the
// thread) and stays valid after the transport is gone.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <utility>

#include "fake_lsp_server.hpp"
#include "widgetbox/code/lsp_transport.hpp"

namespace wb::code::test {

namespace fake_detail {

struct Shared {
    explicit Shared(FakeLspServer::Options o, std::size_t cap) : server(std::move(o)), capacity(cap) {}
    FakeLspServer server;
    const std::size_t capacity;
    std::atomic<bool> terminated{false};
    std::mutex m;
    std::condition_variable cv;
    std::string in, out, err;
    std::size_t outPos = 0, errPos = 0;
    bool inputClosed = false;
    bool stop = false;
    bool killed = false;

    bool done() const { return killed || server.exited(); }
};

}  // namespace fake_detail

// The test's handle on a FakeTransport's server; valid after the transport is destroyed.
class FakeServerLink {
public:
    explicit FakeServerLink(std::shared_ptr<fake_detail::Shared> s) : s_(std::move(s)) {}
    template <class F>
    auto withServer(F f) const {
        std::lock_guard lock(s_->m);
        return f(static_cast<const FakeLspServer&>(s_->server));
    }
    // Thread-safe: the server thread frames and writes it on its next turn.
    void sendFromServer(Json message) const {
        std::lock_guard lock(s_->m);
        s_->server.inject(std::move(message));
        s_->cv.notify_all();
    }
    // Raw bytes, written as they are (malformed frames).
    void sendRawFromServer(std::string bytes) const {
        std::lock_guard lock(s_->m);
        s_->server.injectRaw(std::move(bytes));
        s_->cv.notify_all();
    }
    bool terminated() const { return s_->terminated.load(); }

private:
    std::shared_ptr<fake_detail::Shared> s_;
};

class FakeTransport final : public LspTransport {
public:
    // Past inputCapacity unread bytes, write() returns NotReady (the server's stdin pipe is full).
    explicit FakeTransport(FakeLspServer::Options o,
                           std::size_t inputCapacity = std::numeric_limits<std::size_t>::max())
        : s_(std::make_shared<fake_detail::Shared>(std::move(o), inputCapacity)) {
        thread_ = std::thread([s = s_] { run(*s); });
    }
    ~FakeTransport() override { terminate(); }
    FakeTransport(const FakeTransport&) = delete;
    FakeTransport& operator=(const FakeTransport&) = delete;

    IoResult read(std::span<std::byte> out) override {
        std::lock_guard lock(s_->m);
        return take(s_->out, s_->outPos, out, s_->done());
    }
    IoResult readError(std::span<std::byte> out) override {
        std::lock_guard lock(s_->m);
        return take(s_->err, s_->errPos, out, s_->done());
    }
    IoResult write(std::span<const std::byte> in) override {
        std::lock_guard lock(s_->m);
        if (s_->inputClosed || s_->done()) return {0, IoStatus::Error};
        const std::size_t room = s_->capacity - std::min(s_->capacity, s_->in.size());
        const std::size_t n = std::min(room, in.size());
        if (n == 0) return {0, in.empty() ? IoStatus::Ok : IoStatus::NotReady};
        s_->in.append(reinterpret_cast<const char*>(in.data()), n);
        s_->cv.notify_all();
        return {n, IoStatus::Ok};
    }
    void closeInput() override {
        std::lock_guard lock(s_->m);
        s_->inputClosed = true;
        s_->cv.notify_all();
    }
    // Stops and joins the server thread; a server still running counts as killed.
    void terminate() override {
        {
            std::lock_guard lock(s_->m);
            s_->stop = true;
            s_->cv.notify_all();
        }
        if (thread_.joinable()) thread_.join();
        std::lock_guard lock(s_->m);
        if (!s_->server.exited()) s_->killed = true;
        s_->terminated.store(true);
    }
    // The server's code once it exited (kKilledCode once terminated while running), and only
    // after both output queues were read to the end (P7).
    std::optional<int> exitCode() override {
        std::lock_guard lock(s_->m);
        if (!s_->done() || !s_->out.empty() || !s_->err.empty()) return std::nullopt;
        return s_->killed ? kKilledCode : s_->server.exitCode();
    }

    static constexpr int kKilledCode = -9;

    FakeServerLink link() const { return FakeServerLink(s_); }
    template <class F>
    auto withServer(F f) const {
        return link().withServer(std::move(f));
    }
    void sendFromServer(Json message) const { link().sendFromServer(std::move(message)); }
    bool terminated() const { return s_->terminated.load(); }
    std::shared_ptr<const std::atomic<bool>> terminatedFlag() const {
        return std::shared_ptr<const std::atomic<bool>>(s_, &s_->terminated);
    }

private:
    // Like a pipe: Closed (with the last bytes) once the server is gone and everything it wrote
    // was read; NotReady while it is running and has written nothing new.
    static IoResult take(std::string& q, std::size_t& pos, std::span<std::byte> out, bool done) {
        const std::size_t n = std::min(out.size(), q.size() - pos);
        if (n > 0) std::memcpy(out.data(), q.data() + pos, n);
        pos += n;
        if (pos == q.size()) {
            q.clear();
            pos = 0;
        } else if (pos > (std::size_t{1} << 20) && pos > q.size() / 2) {
            q.erase(0, pos);
            pos = 0;
        }
        if (done && q.empty()) return {n, IoStatus::Closed};
        return {n, n > 0 || out.empty() ? IoStatus::Ok : IoStatus::NotReady};
    }

    static void run(fake_detail::Shared& s) {
        std::unique_lock lock(s.m);
        while (!s.stop) {
            if (!s.server.exited()) {
                if (s.server.reading() && !s.in.empty()) {
                    std::string chunk = std::exchange(s.in, {});
                    s.out += s.server.receive(chunk);
                }
                if (s.inputClosed && s.in.empty() && s.server.reading()) s.server.endOfInput();
                s.out += s.server.poll(std::chrono::steady_clock::now());
                s.err += s.server.errorOutput();
            }
            s.cv.wait_for(lock, std::chrono::milliseconds(1));
        }
    }

    std::shared_ptr<fake_detail::Shared> s_;
    std::thread thread_;
};

}  // namespace wb::code::test
