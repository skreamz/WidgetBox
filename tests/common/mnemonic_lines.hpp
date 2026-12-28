#pragma once
// The lines that menus and menu bars draw under their mnemonics, and the glyphs above them, read back
// from what a window painted.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <vector>

#include "widgetbox/draw.hpp"
#include "widgetbox/geometry.hpp"

namespace wb::test {

// The box of the quad whose six indices start at `at`.
inline Rect quadBox(const DrawList& dl, std::uint32_t at) {
    float x0 = HUGE_VALF, y0 = HUGE_VALF, x1 = -HUGE_VALF, y1 = -HUGE_VALF;
    for (std::uint32_t k = 0; k < 6; ++k) {
        const Vec2 p = dl.vertices[dl.indices[at + k]].pos;
        x0 = std::min(x0, p.x);
        y0 = std::min(y0, p.y);
        x1 = std::max(x1, p.x);
        y1 = std::max(y1, p.y);
    }
    return {x0, y0, x1 - x0, y1 - y0};
}

// The solid axis-aligned quads one pixel high in colour `c`.
inline std::vector<Rect> mnemonicLines(const DrawList& dl, Color c) {
    std::vector<Rect> out;
    for (const DrawCmd& cmd : dl.commands) {
        if (cmd.effect != Effect::Solid) continue;
        for (std::uint32_t i = cmd.indexOffset; i + 6 <= cmd.indexOffset + cmd.indexCount; i += 3) {
            const std::uint32_t a = dl.indices[i];
            bool quad = true;
            std::uint32_t k = 0;
            for (const std::uint32_t corner : {0u, 1u, 2u, 0u, 2u, 3u}) quad = quad && dl.indices[i + k++] == a + corner;
            if (!quad || dl.vertices[a].color != c.packABGR()) continue;
            const Rect r = quadBox(dl, i);
            const Vec2 p = dl.vertices[a].pos, q = dl.vertices[a + 1].pos;
            if (std::fabs(r.h - 1) < 1e-3f && (p.x == q.x || p.y == q.y)) out.push_back(r);
        }
    }
    return out;
}

}  // namespace wb::test
