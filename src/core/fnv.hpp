#pragma once

#include <bit>
#include <cstdint>

#include "widgetbox/color.hpp"
#include "widgetbox/geometry.hpp"

namespace wb {
struct LayerFx;
}

namespace wb::detail {

// 64-bit FNV-1a, fed field by field (never padding bytes).
struct Fnv {
    std::uint64_t h = 14695981039346656037ull;
    void byte(std::uint8_t b) {
        h ^= b;
        h *= 1099511628211ull;
    }
    void u32(std::uint32_t v) {
        for (int i = 0; i < 4; ++i) byte(static_cast<std::uint8_t>(v >> (8 * i)));
    }
    void u64(std::uint64_t v) {
        u32(static_cast<std::uint32_t>(v));
        u32(static_cast<std::uint32_t>(v >> 32));
    }
    void f32(float v) { u32(std::bit_cast<std::uint32_t>(v == 0.f ? 0.f : v)); }
    void rect(Rect r) {
        f32(r.x);
        f32(r.y);
        f32(r.w);
        f32(r.h);
    }
    void color(Color c) { u32(c.packABGR()); }
};

// What a layer's (or backdrop's) composite looks like, its rects rebased by (ox, oy): the time
// only for a time-driven composite (painter.cpp).
void hashLayerFx(Fnv& f, const LayerFx& fx, float ox, float oy);

}  // namespace wb::detail
