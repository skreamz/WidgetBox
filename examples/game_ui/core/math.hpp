#pragma once

#include <functional>
#include <optional>

#include "widgetbox/geometry.hpp"
#include "widgetbox/world_anchor.hpp"

// The game example's GPU-free core: camera math (world: x east, y up, -z north; right-handed).
namespace game {

// Column-major: element (row r, column c) is m[c * 4 + r].
struct Mat4 {
    float m[16];
    static Mat4 identity();
};
Mat4 operator*(const Mat4& a, const Mat4& b);

// Vulkan clip space (y down, z 0..1); SDL_GPU uses the same convention.
Mat4 perspectiveVk(float fovYRadians, float aspect, float nearZ, float farZ);
Mat4 lookAt(wb::Vec3 eye, wb::Vec3 target, wb::Vec3 up);
Mat4 translate(wb::Vec3 t);
Mat4 rotateY(float radians);
Mat4 scale(wb::Vec3 s);

struct Ray {
    wb::Vec3 origin, dir;  // dir is unit length
};

struct Camera {
    wb::Vec3 position{0, 6, 10};
    // Yaw 0 looks north (-z), turning clockwise seen from above (+yaw looks east); pitch < 0
    // looks down.
    float yaw = 0, pitch = -0.45f, fovY = 1.0472f, nearZ = 0.1f, farZ = 200.f;

    wb::Vec3 forward() const;
    Mat4 view() const;
    Mat4 proj(wb::Size viewport) const;
    Mat4 viewProj(wb::Size viewport) const;
    // The ray through a pixel of the viewport (origin top-left, y down).
    Ray rayThrough(wb::Vec2 screen, wb::Size viewport) const;
};

// The point as a fraction of the viewport ((0, 0) top-left), or nullopt for an empty viewport or
// a non-finite result. A point behind the camera keeps its side (it is divided by |w|) and says
// so through `behind`. `distance` is the view depth |w|.
std::optional<wb::Projection> projectPoint(const Mat4& viewProj, wb::Vec3 p, wb::Size viewport);

// A projector that reads the camera and the viewport at every call, so a window resize or a
// moved camera needs no rebuild. `cam` must outlive it.
wb::WorldProjector makeProjector(const Camera& cam, std::function<wb::Size()> viewport);

}  // namespace game
