#pragma once
// Helpers for the LSP tests. Answers reach the UI only through Context::update, so a step that must
// happen "before the answer" is done with no update in between (P6). The real-time deadlines here
// are hang guards only, never performance bounds.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <thread>
#include <utility>

#include "lsp_rpc.hpp"

#include "widgetbox/context.hpp"

namespace wb::code::test {

// Alternates ctx.update(dt) and a 1 ms sleep until done() or `seconds` of real time passed.
// Cases that need Context timers pass dt (e.g. 0.02) so the Context's injected clock advances.
inline bool pumpUntil(wb::Context& ctx, const std::function<bool()>& done, double seconds = 10, double dt = 0) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    for (;;) {
        if (done()) return true;
        if (std::chrono::steady_clock::now() > deadline) return false;
        ctx.update(dt);
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

// Sleeps (with no ctx.update, so nothing is delivered) until done() or `seconds` of real time.
inline bool waitUntil(const std::function<bool()>& done, double seconds = 10) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    while (!done()) {
        if (std::chrono::steady_clock::now() > deadline) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

// Adjusts the RpcConfig of the LspClients started on this thread while it lives (the test-only
// lspClientConfigHook), and restores the previous hook however the scope ends.
struct ConfigHook {
    std::function<void(wb::code::detail::RpcConfig&)> previous;
    explicit ConfigHook(std::function<void(wb::code::detail::RpcConfig&)> f)
        : previous(std::exchange(wb::code::detail::lspClientConfigHook(), std::move(f))) {}
    ~ConfigHook() { wb::code::detail::lspClientConfigHook() = std::move(previous); }
    ConfigHook(const ConfigHook&) = delete;
    ConfigHook& operator=(const ConfigHook&) = delete;
};

// A clock for RpcConfig::now that moves only when the test says so. Shared, so it may outlive
// the connection on its I/O thread.
struct ManualClock {
    std::shared_ptr<std::atomic<std::int64_t>> ns = std::make_shared<std::atomic<std::int64_t>>(0);
    std::function<std::chrono::steady_clock::time_point()> fn() const {
        return [n = ns] {
            return std::chrono::steady_clock::time_point(
                std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::nanoseconds(n->load())));
        };
    }
    void advance(double seconds) const { ns->fetch_add(static_cast<std::int64_t>(seconds * 1e9)); }
};

}  // namespace wb::code::test
