#pragma once

#include <string_view>
#include <vector>

#include "widgetbox/draw.hpp"
#include "widgetbox/geometry.hpp"

namespace wb {

// `dst` rects are relative to the text origin, in logical units.
struct GlyphRun {
    TextureId atlas{TextureId::Invalid};
    Effect effect{Effect::Textured};
    std::vector<Rect> dst;
    std::vector<Rect> uv;
    Size size{};
};

// Text measuring and shaping seam. `scale` (dpi * user scale) lets an implementation rasterize
// at physical size; all returned geometry stays in logical units.
class FontProvider {
public:
    virtual ~FontProvider() = default;
    virtual Size measure(std::string_view utf8, std::string_view family, float sizeLogical, float scale) = 0;
    virtual GlyphRun shape(std::string_view utf8, std::string_view family, float sizeLogical, float scale) = 0;
};

// Deterministic test font: each code point is 0.6 * size wide and 1.2 * size tall, atlas
// TextureId{1}, every glyph uv {0, 0, 1, 1}.
class MonoTestFont : public FontProvider {
public:
    Size measure(std::string_view utf8, std::string_view family, float sizeLogical, float scale) override;
    GlyphRun shape(std::string_view utf8, std::string_view family, float sizeLogical, float scale) override;
};

}  // namespace wb
