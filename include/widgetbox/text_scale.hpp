#pragma once

namespace wb {

/// @addtogroup mobile
/// @{

/// How a Context follows the system text size (Context::textScaleSettings). Off by default: a
/// desktop app or a game keeps its fonts until it opts in. A platform's defaults come from
/// PlatformBackend::textScaleDefaults().
struct TextScaleSettings {
    bool followSystem = false;  ///< use the system text size at all
    float maxScale = 3.0f;      ///< cap on the system factor (>= 1)

    friend bool operator==(const TextScaleSettings&, const TextScaleSettings&) = default;
};

/// @}

}  // namespace wb
