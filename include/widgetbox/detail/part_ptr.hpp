#pragma once
// Internal: a widget's pointer to one of its parts that the app can reach, and remove, through children().

#include "widgetbox/signal.hpp"

namespace wb::detail {

/// @cond WB_INTERNAL
// Null once the part is destroyed. A member of the widget that keeps the part, so it does not move.
template <class W>
class PartPtr {
public:
    PartPtr() = default;
    PartPtr(const PartPtr&) = delete;
    PartPtr& operator=(const PartPtr&) = delete;
    PartPtr& operator=(W* part) {
        gone_.disconnect();
        part_ = part;
        if (part)
            gone_ = part->destroyed.connect([this] {
                part_ = nullptr;
                gone_.disconnect();
            });
        return *this;
    }
    W* get() const { return part_; }
    W* operator->() const { return part_; }
    operator W*() const { return part_; }

private:
    W* part_ = nullptr;
    ScopedConnection gone_;
};
/// @endcond

}  // namespace wb::detail
