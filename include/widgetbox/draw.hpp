#pragma once

#include <cstdint>
#include <vector>

#include "widgetbox/geometry.hpp"

namespace wb {

enum class TextureId : std::uint32_t { None = 0 };

enum class Effect : std::uint8_t { Solid, Textured, SdfText, Shadow };

// Positions are physical pixels. `color` is Color::packABGR().
struct Vertex {
    Vec2 pos;
    Vec2 uv;
    std::uint32_t color{};
};

// `clip` is in physical pixels (usable directly as a scissor rect).
// `shadowParams` = {radius, blur} in physical pixels, used by Effect::Shadow only.
struct DrawCmd {
    TextureId texture{TextureId::None};
    Effect effect{Effect::Solid};
    Rect clip{};
    std::uint32_t indexOffset{}, indexCount{};
    Vec2 shadowParams{};
};

struct DrawList {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<DrawCmd> commands;

    void clear() {
        vertices.clear();
        indices.clear();
        commands.clear();
    }
};

}  // namespace wb
