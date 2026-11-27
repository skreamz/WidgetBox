#include "convex.hpp"

#include <cmath>
#include <utility>

namespace wb::detail {

namespace {

bool allFinite(std::span<const Vec2> pts) {
    for (Vec2 p : pts)
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) return false;
    return true;
}

}  // namespace

void clipConvex(std::span<const Vec2> subject, std::span<const Vec2> clip, std::vector<Vec2>& out) {
    out.clear();
    const std::size_t m = clip.size();
    if (subject.size() < 3 || m < 3 || !allFinite(subject) || !allFinite(clip)) return;
    float area = 0.f;
    for (std::size_t i = 0; i < m; ++i) {
        const Vec2 a = clip[i], b = clip[(i + 1) % m];
        area += a.x * b.y - b.x * a.y;
    }
    if (!(std::fabs(area) > 0.f) || !std::isfinite(area)) return;
    const float sign = area > 0.f ? 1.f : -1.f;
    // The second buffer; it keeps its capacity between calls.
    thread_local std::vector<Vec2> other;
    std::vector<Vec2>* in = &other;
    std::vector<Vec2>* dst = &out;
    other.assign(subject.begin(), subject.end());
    for (std::size_t e = 0; e < m && !in->empty(); ++e) {
        const Vec2 a = clip[e], b = clip[(e + 1) % m];
        const Vec2 d = b - a;
        // Positive inside, whatever the clip's winding.
        auto dist = [&](Vec2 p) { return sign * (d.x * (p.y - a.y) - d.y * (p.x - a.x)); };
        dst->clear();
        const std::size_t n = in->size();
        for (std::size_t i = 0; i < n; ++i) {
            const Vec2 p = (*in)[i], q = (*in)[(i + 1) % n];
            const float dp = dist(p), dq = dist(q);
            if (dp >= 0.f) dst->push_back(p);
            if ((dp >= 0.f) != (dq >= 0.f)) {
                const float t = dp / (dp - dq);
                dst->push_back(p + (q - p) * t);
            }
        }
        std::swap(in, dst);
    }
    if (in != &out) out.assign(in->begin(), in->end());
    // Drop repeated points (a vertex on a clip edge is emitted twice).
    std::size_t k = 0;
    for (std::size_t i = 0; i < out.size(); ++i) {
        const Vec2 d = k ? out[i] - out[k - 1] : Vec2{1.f, 1.f};
        if (std::fabs(d.x) > 1e-5f || std::fabs(d.y) > 1e-5f) out[k++] = out[i];
    }
    while (k > 1 && std::fabs(out[k - 1].x - out[0].x) <= 1e-5f && std::fabs(out[k - 1].y - out[0].y) <= 1e-5f) --k;
    out.resize(k);
    if (out.size() < 3) {
        out.clear();
        return;
    }
    // Shapes that only touch leave a zero-area sliver: that is no overlap.
    float sliver = 0.f;
    for (std::size_t i = 0; i < out.size(); ++i) {
        const Vec2 a = out[i], b = out[(i + 1) % out.size()];
        sliver += a.x * b.y - b.x * a.y;
    }
    if (!(std::fabs(sliver) > 1e-5f * std::fabs(area) + 1e-9f)) out.clear();
}

}  // namespace wb::detail
