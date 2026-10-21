#pragma once
#include <cstdint>

#include "widgetbox/context.hpp"
#include "widgetbox/widget.hpp"

namespace wb {
struct TestAccess {
    static void setState(Widget& w, std::uint8_t s) { w.setState(s); }
    static void clearRedraw(Context& c) { c.needsRedraw_ = false; }
};
namespace test {
// Reaches Widget's private state setter via `friend struct TestAccess`.
inline void setState(Widget& w, std::uint8_t s) { TestAccess::setState(w, s); }
// Stands in for render()'s clear until Task 10.
inline void clearRedraw(Context& c) { TestAccess::clearRedraw(c); }
}  // namespace test
}  // namespace wb
