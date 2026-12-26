#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace wb {

/// @addtogroup app
/// @{

struct TestAccess;

/// @cond WB_INTERNAL
namespace detail {
class EmissionWatch;
// A Signal's emissions: how many started, and how many are running now (nested ones). A view
// compares them with the ones its own slot has handled (ItemView::behindModel).
struct EmissionCounts {
    std::uint64_t started = 0;
    int depth = 0;
    EmissionWatch* watches = nullptr;  // a list through EmissionWatch::next_
};
// Reads a signal's counts, and calls `ended(owner)` whenever one of its emissions ended, also by
// an exception and also when no slot of the owner ran. The call must not throw, run user code or
// attach or detach a watch.
class EmissionWatch {
public:
    using Ended = void (*)(void* owner) noexcept;
    EmissionWatch() = default;
    EmissionWatch(const EmissionWatch&) = delete;
    EmissionWatch& operator=(const EmissionWatch&) = delete;
    ~EmissionWatch() { detach(); }

    // Null counts: no signal.
    void attach(std::shared_ptr<EmissionCounts> counts, Ended ended, void* owner) noexcept {
        detach();
        counts_ = std::move(counts);
        ended_ = ended;
        owner_ = owner;
        if (counts_) next_ = std::exchange(counts_->watches, this);
    }
    void detach() noexcept {
        if (!counts_) return;
        EmissionWatch** at = &counts_->watches;
        while (*at != this) at = &(*at)->next_;
        *at = next_;
        next_ = nullptr;
        counts_.reset();
    }
    explicit operator bool() const { return counts_ != nullptr; }
    const EmissionCounts* operator->() const { return counts_.get(); }

    static void notify(const EmissionCounts& c) noexcept {
        for (const EmissionWatch* w = c.watches; w; w = w->next_) w->ended_(w->owner_);
    }

private:
    std::shared_ptr<EmissionCounts> counts_;  // kept: the Signal may go first
    EmissionWatch* next_ = nullptr;
    Ended ended_ = nullptr;
    void* owner_ = nullptr;
};
struct SignalProbe;
}  // namespace detail
/// @endcond

/// Copyable, non-owning handle to a connected slot. Safe to use after the
/// Signal is destroyed (it then reports disconnected and disconnect is a no-op).
class Connection {
public:
    Connection() = default;

    void disconnect() {
        if (auto f = flag_.lock()) *f = false;
    }
    bool connected() const {
        auto f = flag_.lock();
        return f && *f;
    }

private:
    template <class...> friend class Signal;
    explicit Connection(std::weak_ptr<bool> f) : flag_(std::move(f)) {}
    std::weak_ptr<bool> flag_;
};

/// Move-only RAII wrapper: disconnects on destruction.
class ScopedConnection {
public:
    ScopedConnection() = default;
    ScopedConnection(Connection c) : conn_(std::move(c)) {}
    ScopedConnection(const ScopedConnection&) = delete;
    ScopedConnection& operator=(const ScopedConnection&) = delete;
    ScopedConnection(ScopedConnection&& o) noexcept : conn_(std::exchange(o.conn_, {})) {}
    ScopedConnection& operator=(ScopedConnection&& o) noexcept {
        if (this != &o) {
            conn_.disconnect();
            conn_ = std::exchange(o.conn_, {});
        }
        return *this;
    }
    ~ScopedConnection() { conn_.disconnect(); }

    void disconnect() { conn_.disconnect(); }
    bool connected() const { return conn_.connected(); }

private:
    Connection conn_;
};

/// A list of callbacks (slots) that emit() calls in connection order with its arguments. Not
/// thread-safe; copying is disabled, moving keeps the connections.
template <class... Args>
class Signal {
public:
    Signal() : block_(std::make_shared<Block>()) {}
    Signal(const Signal&) = delete;
    Signal& operator=(const Signal&) = delete;
    /// A moved-from Signal is left valid and empty.
    Signal(Signal&& o) noexcept : block_(std::exchange(o.block_, std::make_shared<Block>())) {}
    Signal& operator=(Signal&& o) noexcept {
        if (this != &o) {
            disconnectAll();
            block_ = std::exchange(o.block_, std::make_shared<Block>());
        }
        return *this;
    }
    /// Disconnects everything so an in-progress emit stops calling slots.
    ~Signal() { disconnectAll(); }

    /// Dead slots are dropped when the slot vector reaches a threshold (8, then twice the live
    /// count after each compaction), so connect is amortised O(1) however many connections were
    /// dropped before.
    Connection connect(std::function<void(Args...)> fn) {
        if (!fn) return {};
        if (block_->slots.size() >= block_->compactAt) {
            compact();
            block_->compactAt = std::max<std::size_t>(8, 2 * block_->slots.size());
        }
        auto alive = std::make_shared<bool>(true);
        block_->slots.push_back(std::make_shared<Entry>(Entry{std::move(fn), alive}));
        return Connection{alive};
    }

    /// Slots connected during an emit are not called until the next emit.
    void emit(Args... args) {
        // Keep the block alive even if a slot destroys the Signal.
        auto block = block_;
        const std::size_t n = block->slots.size();
        ++block->started;
        ++block->depth;
        struct Guard {
            Block& b;
            ~Guard() {
                --b.depth;
                b.compact();
                if (b.watches) detail::EmissionWatch::notify(b);
            }
        } guard{*block};
        for (std::size_t i = 0; i < n; ++i) {
            // Hold the entry: the vector may reallocate if a slot connects.
            auto entry = block->slots[i];
            if (entry->isAlive()) entry->fn(args...);
        }
    }

    std::size_t size() const {
        return static_cast<std::size_t>(std::count_if(
            block_->slots.begin(), block_->slots.end(),
            [](const std::shared_ptr<Entry>& e) { return e->isAlive(); }));
    }

    void clear() { disconnectAll(); }

private:
    friend struct TestAccess;
    /// @cond WB_INTERNAL
    friend struct detail::SignalProbe;
    /// @endcond
    struct Entry {
        std::function<void(Args...)> fn;
        std::shared_ptr<bool> alive;
        bool isAlive() const { return *alive; }
    };
    struct Block : detail::EmissionCounts {
        std::vector<std::shared_ptr<Entry>> slots;
        std::size_t compactAt = 8;
        std::size_t compactions = 0;  ///< compactions run (read by tests)
        void compact() {
            if (depth != 0) return;
            ++compactions;
            std::erase_if(slots, [](const std::shared_ptr<Entry>& e) { return !e->isAlive(); });
        }
    };
    void compact() { block_->compact(); }
    void disconnectAll() {
        for (auto& e : block_->slots) *e->alive = false;
        compact();
    }

    std::shared_ptr<Block> block_;
};

/// @}

/// @cond WB_INTERNAL
namespace detail {
struct SignalProbe {
    // Valid after the Signal is gone too.
    template <class... Args>
    static std::shared_ptr<EmissionCounts> emissions(const Signal<Args...>& s) {
        return s.block_;
    }
};
}  // namespace detail
/// @endcond

} // namespace wb
