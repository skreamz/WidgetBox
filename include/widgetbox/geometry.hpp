#pragma once

#include <algorithm>
#include <concepts>
#include <optional>

namespace wb {

/// @addtogroup layout
/// @{

/// A point or offset. Widget geometry is in layout units.
struct Vec2 {
    float x{}, y{};
    friend constexpr Vec2 operator+(Vec2 a, Vec2 b) { return {a.x + b.x, a.y + b.y}; }
    friend constexpr Vec2 operator-(Vec2 a, Vec2 b) { return {a.x - b.x, a.y - b.y}; }
    friend constexpr Vec2 operator*(Vec2 a, float s) { return {a.x * s, a.y * s}; }
    friend constexpr bool operator==(Vec2, Vec2) = default;
};

/// A point in a 3D world, as the world anchors and transients project it.
struct Vec3 {
    float x = 0, y = 0, z = 0;
    friend constexpr bool operator==(Vec3, Vec3) = default;
};

/// A width and a height.
struct Size {
    float w{}, h{};
    friend constexpr bool operator==(Size, Size) = default;
};

/// Distances in from each edge of a rect: padding, margins, safe areas.
struct Insets {
    float left{}, top{}, right{}, bottom{};
    static constexpr Insets all(float v) { return {v, v, v, v}; }
    friend constexpr bool operator==(Insets, Insets) = default;
};

/// An axis-aligned rectangle: top-left corner (x, y), width w and height h. Its left and top
/// edges are inside it, its right and bottom edges outside (contains()).
struct Rect {
    float x{}, y{}, w{}, h{};

    constexpr bool contains(Vec2 p) const {
        return p.x >= x && p.x < x + w && p.y >= y && p.y < y + h;
    }
    constexpr Rect inset(Insets i) const {
        return {x + i.left, y + i.top,
                (std::max)(0.f, w - i.left - i.right),
                (std::max)(0.f, h - i.top - i.bottom)};
    }
    constexpr Rect intersect(Rect o) const {
        float x0 = (std::max)(x, o.x), y0 = (std::max)(y, o.y);
        float x1 = (std::min)(x + w, o.x + o.w), y1 = (std::min)(y + h, o.y + o.h);
        return {x0, y0, (std::max)(0.f, x1 - x0), (std::max)(0.f, y1 - y0)};
    }
    constexpr Vec2 center() const { return {x + w * 0.5f, y + h * 0.5f}; }
    constexpr bool empty() const { return w <= 0.f || h <= 0.f; }
    friend constexpr bool operator==(Rect, Rect) = default;
};

/// An std::optional<float> that is also built from an integer, so `preferred.w = 96` and
/// `{.fontSize = 24}` convert in this constructor, in the caller's code. It is an
/// std::optional<float> in every other way; two disengaged values compare equal.
// Through std::optional<float>'s own converting template the int would become a float inside
// <optional>, which MSVC /W4 reports there (C4244) even for a constant.
struct OptionalFloat : std::optional<float> {
    constexpr OptionalFloat() noexcept = default;
    constexpr OptionalFloat(std::nullopt_t) noexcept {}
    constexpr OptionalFloat(float v) noexcept : std::optional<float>(v) {}
    template <std::integral I>
        requires(!std::same_as<I, bool>)
    constexpr OptionalFloat(I v) noexcept : std::optional<float>(static_cast<float>(v)) {}
    constexpr OptionalFloat(const std::optional<float>& o) noexcept : std::optional<float>(o) {}
    template <std::same_as<OptionalFloat> T>
    friend constexpr bool operator==(const T& a, const T& b) noexcept {
        return static_cast<const std::optional<float>&>(a) == static_cast<const std::optional<float>&>(b);
    }
};

/// @}

}  // namespace wb
