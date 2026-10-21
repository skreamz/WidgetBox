#pragma once
// widgetbox::text: real text (FreeType + HarfBuzz) as an opt-in add-on to widgetbox::core.
// No FreeType or HarfBuzz header is included here: FontSystem keeps them behind a pimpl.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/font.hpp"

namespace wb::text {

// The embedded Inter 4.1 faces (SIL OFL 1.1, see third_party/inter/OFL.txt).
std::span<const std::byte> interRegular();
std::span<const std::byte> interSemiBold();

/// `pageSize` is clamped to [32, 8192], `maxPages` to >= 1 and `maxRasterPx` to [8, 1024].
struct FontSystemOptions {
    int pageSize = 1024;
    int maxPages = 4;
    float maxRasterPx = 256;
    bool embeddedInter = true;  // register "Inter" (face 0) and "Inter SemiBold" (face 1)
};

/// One shaped glyph. `advance`, `dx` and `dy` are in layout units; `dy` is y-down (HarfBuzz's
/// y offset negated). `face` is the index returned by FontSystem::addFont (or 0/1 for the
/// embedded Inter faces). `cluster` is the byte offset of the glyph's cluster in the input.
struct ShapedGlyph {
    int face;
    std::uint32_t glyph;
    std::uint32_t cluster;
    float advance, dx, dy;
};

/// FreeType + HarfBuzz font provider. A family is a fallback chain of faces: its first face is
/// the primary (line metrics, .notdef); glyphs it lacks are reshaped with the next face, and so
/// on. An unknown family uses the default family, which is the first family added.
/// Must not outlive the Context it was created with.
class FontSystem final : public FontProvider {
public:
    explicit FontSystem(Context& ctx, FontSystemOptions opts = {});
    ~FontSystem() override;
    FontSystem(const FontSystem&) = delete;
    FontSystem& operator=(const FontSystem&) = delete;

    /// Copies `data` and appends the face to `family`'s chain. Returns the face index, or -1 if
    /// FreeType or HarfBuzz rejects the data.
    int addFont(std::string_view family, std::span<const std::byte> data);

    /// Shapes one line (no wrapping, no newline handling). Glyphs are in visual order within
    /// each script run; runs are in logical order (no UAX #9). Empty if size * scale is not a
    /// positive finite number, if scale is not, or if the family chain has no faces.
    std::vector<ShapedGlyph> shapeLine(std::string_view utf8, std::string_view family, float size, float scale);

    FontMetrics metrics(std::string_view family, float sizeLogical, float scale) override;
    Size measure(std::string_view utf8, std::string_view family, float sizeLogical, float scale,
                 const TextOptions& opts) override;
    GlyphRun shape(std::string_view utf8, std::string_view family, float sizeLogical, float scale,
                   const TextOptions& opts) override;
    void beginFrame() override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace wb::text
