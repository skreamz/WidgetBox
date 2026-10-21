#pragma once
#include <cstdint>

#include "widgetbox/widget.hpp"

namespace wb {
struct TestAccess {
    static void setState(Widget& w, std::uint8_t s) { w.setState(s); }
};
namespace test {
// Reaches Widget's private state setter via `friend struct TestAccess`.
inline void setState(Widget& w, std::uint8_t s) { TestAccess::setState(w, s); }
}  // namespace test
}  // namespace wb
