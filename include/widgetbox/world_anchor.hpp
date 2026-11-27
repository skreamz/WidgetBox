#pragma once

#include <functional>
#include <optional>

#include "widgetbox/geometry.hpp"

namespace wb {

// What the host's camera makes of a 3D position.
struct Projection {
    // The point as a fraction of the WidgetBox window: (0, 0) is the top-left, (1, 1) the
    // bottom-right; it may lie outside that range. Recipe from clip coordinates:
    // x = clip.x / |clip.w| * 0.5 + 0.5, y = 0.5 - clip.y / |clip.w| * 0.5 (dividing by |w|
    // keeps left as left for points behind the camera).
    Vec2 viewport{};
    // The point is behind the camera (clip.w <= 0).
    bool behind = false;
    // Distance from the camera in the host's world units; used only for fade, scale and
    // maxDistance.
    float distance = 0;
};

// Projects a world position. nullopt means "cannot project": the anchor hides.
using WorldProjector = std::function<std::optional<Projection>(Vec3)>;

}  // namespace wb
