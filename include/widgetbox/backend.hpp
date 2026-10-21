#pragma once

#include <cstdint>
#include <string>

#include "widgetbox/geometry.hpp"

namespace wb {

enum class WindowId : std::uint32_t {};

struct WindowDesc {
    std::string title{};
    Size size{800, 600};
    float dpiScale = 1.0f;
    bool detached = false;
};

}  // namespace wb
