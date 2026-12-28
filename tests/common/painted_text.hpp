#pragma once
// Which character each painted glyph shows: a font whose quads carry their character in place of texture
// coordinates, and a window's text read back from them as it stands on screen.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "widgetbox/draw.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/geometry.hpp"

namespace wb::test {

struct NamedGlyphs : MonoTestFont {
    // The atlas of its quads, which no other drawing uses.
    static constexpr TextureId kAtlas{0x7E57};
    GlyphRun shape(std::string_view utf8, std::string_view family, float size, float scale,
                   const TextOptions& opts) override {
        GlyphRun run = MonoTestFont::shape(utf8, family, size, scale, opts);
        run.atlas = kAtlas;
        for (std::size_t i = 0; i < run.uv.size(); ++i) run.uv[i] = {static_cast<float>(letterAt(utf8, run.clusters[i])), 0, 0, 0};
        return run;
    }

private:
    // ASCII as it is, and the Hebrew letters of two bytes as 'A' on (as bidiText writes them).
    static int letterAt(std::string_view s, std::size_t byte) {
        if (byte >= s.size()) return '~';  // an ellipsis
        const auto b = static_cast<unsigned char>(s[byte]);
        if (b < 0x80) return b;
        return b == 0xD7 && byte + 1 < s.size() ? 'A' + (static_cast<unsigned char>(s[byte + 1]) - 0x90) : '?';
    }
};

// The rows of glyphs painted inside `area` (physical pixels), each from left to right, without its spaces.
inline std::vector<std::string> paintedRows(const DrawList& dl, Rect area) {
    struct Glyph {
        float x, y;
        char letter;
    };
    std::vector<Glyph> glyphs;
    for (const auto& c : dl.commands) {
        if (c.texture != NamedGlyphs::kAtlas) continue;
        for (std::uint32_t i = c.indexOffset; i + 5 < c.indexOffset + c.indexCount; i += 6) {
            const Vertex& first = dl.vertices[dl.indices[i]];
            Glyph g{first.pos.x, first.pos.y, static_cast<char>(first.uv.x)};
            for (std::uint32_t k = 1; k < 6; ++k) {
                g.x = std::min(g.x, dl.vertices[dl.indices[i + k]].pos.x);
                g.y = std::min(g.y, dl.vertices[dl.indices[i + k]].pos.y);
            }
            if (g.letter != ' ' && area.contains({g.x + 1, g.y + 1})) glyphs.push_back(g);
        }
    }
    std::ranges::sort(glyphs, [](const Glyph& a, const Glyph& b) { return a.y != b.y ? a.y < b.y : a.x < b.x; });
    std::vector<std::string> out;
    for (std::size_t i = 0; i < glyphs.size(); ++i) {
        if (i == 0 || glyphs[i].y != glyphs[i - 1].y) out.emplace_back();
        out.back() += glyphs[i].letter;
    }
    return out;
}

}  // namespace wb::test
