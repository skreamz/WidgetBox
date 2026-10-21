#pragma once

#include <cstdint>
#include <limits>
#include <string_view>
#include <vector>

#include "widgetbox/draw.hpp"
#include "widgetbox/geometry.hpp"

namespace wb {

/// Layout options. `maxWidth` is in layout units. NaN or +inf means unbounded, except that
/// with `wrap` a NaN-free maxWidth <= 0 gives one cluster per line. `elide` is ignored when
/// `wrap` is set.
struct TextOptions {
    float maxWidth = std::numeric_limits<float>::infinity();
    bool wrap = false;
    bool elide = false;
};

/// Font metrics in layout units.
struct FontMetrics {
    float ascent = 0, descent = 0, lineHeight = 0;
};

// `dst` rects are relative to the top-left of the text box (line 0 top), in layout units.
struct GlyphRun {
    TextureId atlas{TextureId::Invalid};
    Effect effect{Effect::Textured};
    std::vector<Rect> dst;
    std::vector<Rect> uv;
    std::vector<TextureId> pages;         // per glyph; empty means every glyph uses `atlas`
    std::vector<std::uint32_t> clusters;  // per glyph: byte offset into the input
    Size size{};
    int lineCount = 0;
    bool elided = false;
};

// Text measuring and shaping seam. `scale` (dpi * user scale) lets an implementation rasterize
// at physical size; all returned geometry stays in layout units.
class FontProvider {
public:
    virtual ~FontProvider() = default;
    virtual FontMetrics metrics(std::string_view family, float sizeLogical, float scale) = 0;
    virtual Size measure(std::string_view utf8, std::string_view family, float sizeLogical, float scale,
                         const TextOptions& opts) = 0;
    virtual GlyphRun shape(std::string_view utf8, std::string_view family, float sizeLogical, float scale,
                           const TextOptions& opts) = 0;
    /// Called by Context::render() before painting any window. Glyph data referenced by an
    /// earlier frame may be recycled here and only here.
    virtual void beginFrame() {}
};

// Deterministic test font: each code point advances 0.6 * size, lines are 1.2 * size tall
// (ascent 0.8, descent 0.2), atlas TextureId{1}, every glyph uv {0, 0, 1, 1}. Spaces have no
// quad. The ellipsis is one cell.
class MonoTestFont : public FontProvider {
public:
    FontMetrics metrics(std::string_view family, float sizeLogical, float scale) override;
    Size measure(std::string_view utf8, std::string_view family, float sizeLogical, float scale,
                 const TextOptions& opts) override;
    GlyphRun shape(std::string_view utf8, std::string_view family, float sizeLogical, float scale,
                   const TextOptions& opts) override;
};

}  // namespace wb
