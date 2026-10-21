#include <widgetbox/color.hpp>

#include <algorithm>
#include <cmath>

namespace wb {

namespace {
std::uint8_t toByte(float v) {
    if (std::isnan(v)) return 0;
    return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.f, 255.f)));
}
}  // namespace

Color Color::withAlpha(float alpha) const {
    Color c = *this;
    c.a = toByte(std::clamp(alpha, 0.f, 1.f) * 255.f);
    return c;
}

Color lerp(Color a, Color b, float t) {
    t = std::isnan(t) ? 0.f : std::clamp(t, 0.f, 1.f);
    auto ch = [t](std::uint8_t p, std::uint8_t q) { return toByte(static_cast<float>(p) + (static_cast<float>(q) - static_cast<float>(p)) * t); };
    return {ch(a.r, b.r), ch(a.g, b.g), ch(a.b, b.b), ch(a.a, b.a)};
}

}  // namespace wb
