#pragma once
#include <algorithm>
#include <cstddef>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace wb {

// Copyable, non-owning handle to a connected slot. Safe to use after the
// Signal is destroyed (it then reports disconnected and disconnect is a no-op).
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

// Move-only RAII wrapper: disconnects on destruction.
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

template <class... Args>
class Signal {
public:
    Signal() : block_(std::make_shared<Block>()) {}

    Connection connect(std::function<void(Args...)> fn) {
        compact();
        auto alive = std::make_shared<bool>(true);
        block_->slots.push_back(std::make_shared<Entry>(Entry{std::move(fn), alive}));
        return Connection{alive};
    }

    // Slots connected during an emit are not called until the next emit.
    void emit(Args... args) {
        // Keep the block alive even if a slot destroys the Signal.
        auto block = block_;
        const std::size_t n = block->slots.size();
        ++block->depth;
        for (std::size_t i = 0; i < n; ++i) {
            // Hold the entry: the vector may reallocate if a slot connects.
            auto entry = block->slots[i];
            if (entry->isAlive()) entry->fn(args...);
        }
        if (--block->depth == 0) block->compact();
    }

    std::size_t size() const {
        return static_cast<std::size_t>(std::count_if(
            block_->slots.begin(), block_->slots.end(),
            [](const std::shared_ptr<Entry>& e) { return e->isAlive(); }));
    }

    void clear() {
        for (auto& e : block_->slots) *e->alive = false;
        compact();
    }

private:
    struct Entry {
        std::function<void(Args...)> fn;
        std::shared_ptr<bool> alive;
        bool isAlive() const { return *alive; }
    };
    struct Block {
        std::vector<std::shared_ptr<Entry>> slots;
        int depth = 0;
        void compact() {
            if (depth != 0) return;
            std::erase_if(slots, [](const std::shared_ptr<Entry>& e) { return !e->isAlive(); });
        }
    };
    void compact() { block_->compact(); }

    std::shared_ptr<Block> block_;
};

} // namespace wb
