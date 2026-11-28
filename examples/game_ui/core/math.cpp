#include "core/math.hpp"

#include <cmath>

namespace game {

namespace {

float dot(wb::Vec3 a, wb::Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
wb::Vec3 cross(wb::Vec3 a, wb::Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
wb::Vec3 normalized(wb::Vec3 v) {
    const float n = std::sqrt(dot(v, v));
    return n > 0 ? wb::Vec3{v.x / n, v.y / n, v.z / n} : v;
}
float aspectOf(wb::Size vp) { return vp.h > 0 && vp.w > 0 ? vp.w / vp.h : 1.f; }

}  // namespace

Mat4 Mat4::identity() {
    Mat4 r{};
    r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1;
    return r;
}

Mat4 operator*(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int c = 0; c < 4; ++c)
        for (int row = 0; row < 4; ++row) {
            float s = 0;
            for (int k = 0; k < 4; ++k) s += a.m[k * 4 + row] * b.m[c * 4 + k];
            r.m[c * 4 + row] = s;
        }
    return r;
}

Mat4 perspectiveVk(float fovYRadians, float aspect, float nearZ, float farZ) {
    const float f = 1.f / std::tan(fovYRadians * 0.5f);
    Mat4 r{};
    r.m[0] = f / aspect;
    r.m[5] = -f;  // Vulkan's clip y points down
    r.m[10] = farZ / (nearZ - farZ);
    r.m[11] = -1;
    r.m[14] = nearZ * farZ / (nearZ - farZ);
    return r;
}

Mat4 lookAt(wb::Vec3 eye, wb::Vec3 target, wb::Vec3 up) {
    const wb::Vec3 f = normalized({target.x - eye.x, target.y - eye.y, target.z - eye.z});
    const wb::Vec3 s = normalized(cross(f, up));
    const wb::Vec3 u = cross(s, f);
    Mat4 r = Mat4::identity();
    r.m[0] = s.x; r.m[4] = s.y; r.m[8] = s.z;
    r.m[1] = u.x; r.m[5] = u.y; r.m[9] = u.z;
    r.m[2] = -f.x; r.m[6] = -f.y; r.m[10] = -f.z;
    r.m[12] = -dot(s, eye);
    r.m[13] = -dot(u, eye);
    r.m[14] = dot(f, eye);
    return r;
}

Mat4 translate(wb::Vec3 t) {
    Mat4 r = Mat4::identity();
    r.m[12] = t.x; r.m[13] = t.y; r.m[14] = t.z;
    return r;
}

Mat4 rotateY(float a) {
    const float c = std::cos(a), s = std::sin(a);
    Mat4 r = Mat4::identity();
    r.m[0] = c; r.m[8] = s;
    r.m[2] = -s; r.m[10] = c;
    return r;
}

Mat4 scale(wb::Vec3 s) {
    Mat4 r{};
    r.m[0] = s.x; r.m[5] = s.y; r.m[10] = s.z; r.m[15] = 1;
    return r;
}

wb::Vec3 Camera::forward() const {
    const float cp = std::cos(pitch);
    return {std::sin(yaw) * cp, std::sin(pitch), -std::cos(yaw) * cp};
}

Mat4 Camera::view() const {
    const wb::Vec3 f = forward();
    return lookAt(position, {position.x + f.x, position.y + f.y, position.z + f.z}, {0, 1, 0});
}

Mat4 Camera::proj(wb::Size viewport) const {
    return perspectiveVk(fovY, aspectOf(viewport), nearZ, farZ);
}

Mat4 Camera::viewProj(wb::Size viewport) const { return proj(viewport) * view(); }

Ray Camera::rayThrough(wb::Vec2 screen, wb::Size viewport) const {
    const float w = viewport.w > 0 ? viewport.w : 1.f, h = viewport.h > 0 ? viewport.h : 1.f;
    const float nx = 2.f * screen.x / w - 1.f, ny = 2.f * screen.y / h - 1.f;  // y down
    const float t = std::tan(fovY * 0.5f);
    const wb::Vec3 f = forward();
    const wb::Vec3 right = normalized(cross(f, {0, 1, 0}));
    const wb::Vec3 up = cross(right, f);
    const float rx = nx * t * aspectOf(viewport), ry = -ny * t;
    return {position, normalized({f.x + right.x * rx + up.x * ry, f.y + right.y * rx + up.y * ry,
                                  f.z + right.z * rx + up.z * ry})};
}

std::optional<wb::Projection> projectPoint(const Mat4& vp, wb::Vec3 p, wb::Size viewport) {
    if (!(viewport.w > 0) || !(viewport.h > 0)) return std::nullopt;
    auto row = [&](int r) {
        return static_cast<double>(vp.m[r]) * p.x + static_cast<double>(vp.m[4 + r]) * p.y +
               static_cast<double>(vp.m[8 + r]) * p.z + static_cast<double>(vp.m[12 + r]);
    };
    const double cx = row(0), cy = row(1), cw = row(3);
    const double aw = std::fabs(cw);
    if (aw < 1e-9) return std::nullopt;
    // The Vulkan clip y already points down, so it maps straight to the screen's y.
    const float x = static_cast<float>(cx / aw * 0.5 + 0.5);
    const float y = static_cast<float>(cy / aw * 0.5 + 0.5);
    if (!std::isfinite(x) || !std::isfinite(y)) return std::nullopt;
    return wb::Projection{{x, y}, cw <= 0, static_cast<float>(aw)};
}

wb::WorldProjector makeProjector(const Camera& cam, std::function<wb::Size()> viewportFn) {
    return [&cam, viewport = std::move(viewportFn)](wb::Vec3 p) -> std::optional<wb::Projection> {
        const wb::Size vp = viewport();
        return projectPoint(cam.viewProj(vp), p, vp);
    };
}

}  // namespace game
