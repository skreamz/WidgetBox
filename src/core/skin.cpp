#include "widgetbox/skin.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace wb::detail {

namespace {

constexpr std::uint16_t kMaxFrames = 1024;
constexpr std::uint16_t kMaxGap = 4096;
constexpr float kMaxDensity = 16;
constexpr float kDefaultFps = 12, kMaxFps = 240;

float finiteOr0(float v) { return std::isfinite(v) ? v : 0.f; }
float nonNegative(float v) { return std::isfinite(v) && v > 0 ? v : 0.f; }

float cleanFps(float fps) {
    if (!std::isfinite(fps) || fps <= 0) return kDefaultFps;
    return std::min(fps, kMaxFps);
}

// Scales a slice pair down so that it fits `extent` (both already non-negative).
void fitPair(float& a, float& b, float extent) {
    const float sum = a + b;
    if (sum <= extent || sum <= 0) return;
    const float k = extent / sum;
    a *= k;
    b *= k;
    // Rounding may leave the pair a hair over the extent; take it from the second.
    if (a + b > extent) b = std::max(0.f, extent - a);
}

Rect baseRegion(const NineSlice& n) {
    const bool empty = !(n.region.w > 0) || !(n.region.h > 0);
    return empty ? Rect{0, 0, n.textureSize.w, n.textureSize.h} : n.region;
}

std::uint16_t columnsOf(const SkinFrames& f) {
    const std::uint16_t count = std::clamp<std::uint16_t>(f.count, 1, kMaxFrames);
    return f.columns == 0 || f.columns > count ? count : f.columns;
}

}  // namespace

void sanitize(NineSlice& n) {
    if (!std::isfinite(n.density) || n.density <= 0) n.density = 1;
    n.density = std::min(n.density, kMaxDensity);

    SkinFrames& f = n.frames;
    f.count = std::clamp<std::uint16_t>(f.count, 1, kMaxFrames);
    f.columns = columnsOf(f);
    f.gap = std::min(f.gap, kMaxGap);
    f.fps = cleanFps(f.fps);

    n.region = {finiteOr0(n.region.x), finiteOr0(n.region.y), nonNegative(n.region.w),
                nonNegative(n.region.h)};
    n.slice = {nonNegative(n.slice.left), nonNegative(n.slice.top), nonNegative(n.slice.right),
               nonNegative(n.slice.bottom)};

    const float texW = n.textureSize.w, texH = n.textureSize.h;
    const bool sized = std::isfinite(texW) && std::isfinite(texH) && texW > 0 && texH > 0;
    if (n.name != TextureName::Invalid || !sized) return;

    // The region, clamped to the texture; empty means the whole texture.
    if (n.region.w > 0 && n.region.h > 0) {
        const float x0 = std::clamp(n.region.x, 0.f, texW), y0 = std::clamp(n.region.y, 0.f, texH);
        const float x1 = std::clamp(n.region.x + n.region.w, 0.f, texW);
        const float y1 = std::clamp(n.region.y + n.region.h, 0.f, texH);
        n.region = x1 > x0 && y1 > y0 ? Rect{x0, y0, x1 - x0, y1 - y0} : Rect{};
    } else {
        n.region = {};
    }

    // The frames whose rects fit inside the texture (frame 0 always does).
    std::uint16_t fit = 1;
    while (fit < f.count) {
        const Rect r = frameRegion(n, fit);
        if (r.x + r.w > texW || r.y + r.h > texH) break;
        ++fit;
    }
    f.count = fit;
    f.columns = columnsOf(f);

    const Rect base = baseRegion(n);
    fitPair(n.slice.left, n.slice.right, base.w);
    fitPair(n.slice.top, n.slice.bottom, base.h);
}

SkinFrameAt skinFrame(const SkinFrames& f, double elapsed) {
    const std::uint16_t count = std::clamp<std::uint16_t>(f.count, 1, kMaxFrames);
    if (count == 1) return {};
    const double fps = cleanFps(f.fps);
    if (std::isnan(elapsed) || elapsed < 0) elapsed = 0;
    const auto last = static_cast<std::uint16_t>(count - 1);
    // An infinite time, or one whose frame count overflows a double.
    if (!std::isfinite(elapsed * fps)) return f.loop ? SkinFrameAt{0, 1 / fps} : SkinFrameAt{last};
    const double step = std::floor(elapsed * fps);
    const double nextIn = std::max(0.0, (step + 1) / fps - elapsed);
    if (!f.loop) {
        if (step >= last) return {last};
        return {static_cast<std::uint16_t>(step), nextIn};
    }
    return {static_cast<std::uint16_t>(std::fmod(step, static_cast<double>(count))), nextIn};
}

Rect frameRegion(const NineSlice& n, std::uint16_t index) {
    const SkinFrames& f = n.frames;
    const std::uint16_t count = std::clamp<std::uint16_t>(f.count, 1, kMaxFrames);
    const std::uint16_t columns = columnsOf(f);
    const int i = std::min<int>(index, count - 1);
    const Rect base = baseRegion(n);
    const auto gap = static_cast<float>(f.gap);
    return {base.x + static_cast<float>(i % columns) * (base.w + gap),
            base.y + static_cast<float>(i / columns) * (base.h + gap), base.w, base.h};
}

}  // namespace wb::detail
