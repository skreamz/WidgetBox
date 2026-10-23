#pragma once

#include <algorithm>

namespace wb {

struct Vec2 {
    float x{}, y{};
    friend constexpr Vec2 operator+(Vec2 a, Vec2 b) { return {a.x + b.x, a.y + b.y}; }
    friend constexpr Vec2 operator-(Vec2 a, Vec2 b) { return {a.x - b.x, a.y - b.y}; }
    friend constexpr Vec2 operator*(Vec2 a, float s) { return {a.x * s, a.y * s}; }
    friend constexpr bool operator==(Vec2, Vec2) = default;
};

struct Size {
    float w{}, h{};
    friend constexpr bool operator==(Size, Size) = default;
};

struct Insets {
    float left{}, top{}, right{}, bottom{};
    static constexpr Insets all(float v) { return {v, v, v, v}; }
    friend constexpr bool operator==(Insets, Insets) = default;
};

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

}  // namespace wb
