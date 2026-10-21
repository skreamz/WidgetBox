#pragma once
#include <cstdint>

#include "widgetbox/widget.hpp"

namespace wb::test {
// Reaches Widget's private state setter via `friend struct TestAccess`.
void setState(Widget&, std::uint8_t);
}  // namespace wb::test
