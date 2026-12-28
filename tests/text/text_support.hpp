#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/text.hpp"

namespace wb::test {
inline std::vector<std::byte> readFile(const char* path) {
    std::ifstream in(path, std::ios::binary);
    std::vector<std::byte> out;
    std::istreambuf_iterator<char> it(in), end;
    for (; it != end; ++it) out.push_back(static_cast<std::byte>(*it));
    return out;
}
// Noto Sans Hebrew Regular, test-only fallback font.
inline std::vector<std::byte> hebrewFont() { return readFile(WB_TEST_HEBREW_FONT); }
// Noto Naskh Arabic Regular, test-only: its letters join.
inline std::vector<std::byte> arabicFont() { return readFile(WB_TEST_ARABIC_FONT); }

// The bytes of `page` (as last seen by the renderer) inside the normalized `uv` rect, row by row.
inline std::vector<std::byte> texelsIn(const RecordingRenderer& r, TextureId page, Rect uv, int pageSize) {
    std::vector<std::byte> out;
    const auto it = r.textures.find(page);
    if (it == r.textures.end()) return out;
    const auto& px = it->second.pixels;
    const auto ps = static_cast<float>(pageSize);
    const int x0 = static_cast<int>(std::lround(uv.x * ps)), y0 = static_cast<int>(std::lround(uv.y * ps));
    const int w = static_cast<int>(std::lround(uv.w * ps)), h = static_cast<int>(std::lround(uv.h * ps));
    for (int y = std::max(y0, 0); y < std::min(y0 + h, pageSize); ++y)
        for (int x = std::max(x0, 0); x < std::min(x0 + w, pageSize); ++x) {
            const auto i = static_cast<std::size_t>(y) * static_cast<std::size_t>(pageSize) + static_cast<std::size_t>(x);
            if (i < px.size()) out.push_back(px[i]);
        }
    return out;
}

// The largest coverage byte inside `uv`, or 0 if the page is missing.
inline int coverageAt(const RecordingRenderer& r, TextureId page, Rect uv, int pageSize) {
    int m = 0;
    for (auto b : texelsIn(r, page, uv, pageSize)) m = std::max(m, static_cast<int>(b));
    return m;
}

// The physical-px height of the first quad drawn from fs.pages()[0] in the last frame of
// window 0, or 0 if there is none.
inline float glyphQuadHeight(const RecordingRenderer& r, const wb::text::FontSystem& fs) {
    if (r.renderCalls.empty() || r.renderCalls.back().empty() || fs.pages().empty()) return 0;
    const auto& dl = r.renderCalls.back()[0].drawList;
    for (const auto& c : dl.commands) {
        if (c.texture != fs.pages()[0] || c.indexCount < 6) continue;
        float lo = HUGE_VALF, hi = -HUGE_VALF;
        for (std::uint32_t i = 0; i < 6; ++i) {
            const float y = dl.vertices[dl.indices[c.indexOffset + i]].pos.y;
            lo = std::min(lo, y);
            hi = std::max(hi, y);
        }
        return hi - lo;
    }
    return 0;
}
}  // namespace wb::test
