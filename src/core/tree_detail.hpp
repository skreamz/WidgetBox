#pragma once
// Internal: tree helpers shared by the core sources.
#include "widgetbox/widget.hpp"

namespace wb::detail {

// Whether x is root or inside root's subtree (by parents). False for a null x.
inline bool within(const Widget* x, const Widget& root) {
    for (; x; x = x->parent())
        if (x == &root) return true;
    return false;
}

}  // namespace wb::detail
