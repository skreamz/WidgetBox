#pragma once

#include <cstdint>
#include <limits>
#include <string_view>
#include <vector>

#include "widgetbox/draw.hpp"
#include "widgetbox/geometry.hpp"

namespace wb {

/// Layout options. `maxWidth` is in layout units. NaN or +inf means unbounded, except that
/// with `wrap`, maxWidth <= 0 gives one cluster per line. `elide` is ignored when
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
    // Per glyph: byte offset of the glyph's cluster start in the input. For ligatures many bytes
    // map to one glyph; for combining marks many glyphs map to one cluster. Spaces have no quad.
    // The ellipsis glyph's cluster is the byte offset of the first dropped character.
    std::vector<std::uint32_t> clusters;
    Size size{};
    int lineCount = 0;
    bool elided = false;  // text was truncated, even if the ellipsis did not fit and was omitted
};

// Text measuring and shaping seam. `size` (the font size) is in layout units; `scale` is the
// painter scale (dpiScale * userScale), so the physical size is size * scale and an
// implementation can rasterize at it. All returned geometry stays in layout units.
class FontProvider {
public:
    virtual ~FontProvider() = default;
    virtual FontMetrics metrics(std::string_view family, float size, float scale) = 0;
    virtual Size measure(std::string_view utf8, std::string_view family, float size, float scale,
                         const TextOptions& opts) = 0;
    virtual GlyphRun shape(std::string_view utf8, std::string_view family, float size, float scale,
                           const TextOptions& opts) = 0;
    /// Called by Context::render() before painting any window. Not called while the context is
    /// suspended or device-lost, because no frame is painted then. Glyph data referenced by an
    /// earlier frame may be recycled here and only here.
    virtual void beginFrame() {}
};

// Deterministic test font: each code point advances 0.6 * size, lines are 1.2 * size tall
// (ascent 0.8, descent 0.2), atlas TextureId{1}, every glyph uv {0, 0, 1, 1}. Spaces have no
// quad. A tab is a blank four cells wide; other control characters (Cc) have no advance and no
// quad, as with FontSystem. The ellipsis is one cell.
class MonoTestFont : public FontProvider {
public:
    FontMetrics metrics(std::string_view family, float size, float scale) override;
    Size measure(std::string_view utf8, std::string_view family, float size, float scale,
                 const TextOptions& opts) override;
    GlyphRun shape(std::string_view utf8, std::string_view family, float size, float scale,
                   const TextOptions& opts) override;
};

}  // namespace wb
