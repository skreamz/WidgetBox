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
/// on, per cluster (a base plus its marks). A cluster no face covers whole goes to the first face
/// that covers its base (a mark that face lacks shows as its .notdef); a base no face covers
/// shows the primary's .notdef. A tab is a blank four spaces wide (no tab stops yet); other
/// control characters (Cc) have no advance and no quad.
/// An unknown family uses the default family, which is the first family added.
/// Must not outlive the Context it was created with: its destructor destroys the atlas pages
/// through the Context, then its HarfBuzz and FreeType objects. Not thread-safe: use it from the
/// UI thread only (shaping mutates per-face HarfBuzz state).
///
/// Atlas lifecycle:
/// - Glyphs are cached by physical px, so a dpi or userScale change rasterizes new entries; the
///   old ones stay until the next eviction.
/// - Within a frame the atlas only appends pages, so `maxPages` is a soft limit there: a glyph
///   already queued in this frame's DrawList is never moved, evicted or overwritten.
/// - Eviction happens only at frame start, in beginFrame() (called by Context::prepareFrame(), or
///   by Context::render() when no frame was prepared): if more than `maxPages` pages exist, the
///   glyph cache is cleared and every page but the first is destroyed (the first is re-zeroed).
///   A host that paints with Context::paintWindow alone (no Context::render or prepareFrame)
///   should call `ctx.fonts().beginFrame()` at the start of each frame, or it never evicts.
/// - Eviction is all-or-nothing: if one frame's glyphs need more than `maxPages` pages, every
///   frame evicts and re-rasterizes them all (thrashing). Raise `maxPages` or `pageSize` then.
/// - Pages are ordinary Context textures, so suspend/resume and device loss re-upload them from
///   the registry.
///
/// Deferred (not in 1b): full Unicode bidi (UAX #9), SDF/MSDF glyphs for scalable UI, UAX #14
/// line breaking, color emoji, font weight/style selection beyond family names, a shaped-run
/// cache, and IME/text editing (1e).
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
    /// each script run; runs are in logical order. There is no UAX #9 bidi: a mixed line such as
    /// "a <Hebrew letter shin> b" reads correctly, but digits and other neutrals inside an RTL run
    /// are reversed with it ("<shin> 12" shows "21"). Neutrals between an RTL run and a following
    /// LTR run join the LTR run, but a trailing neutral after an RTL run at the end of the line
    /// stays in the RTL run ("a <shin>." shows the "." left of the shin). Empty if scale or
    /// size * scale is not a positive finite number, or if the family chain has no faces. px is
    /// clamped to 8192.
    std::vector<ShapedGlyph> shapeLine(std::string_view utf8, std::string_view family, float size, float scale);

    FontMetrics metrics(std::string_view family, float size, float scale) override;
    Size measure(std::string_view utf8, std::string_view family, float size, float scale,
                 const TextOptions& opts) override;
    /// One quad per visible glyph (blank glyphs such as spaces get none), rasterized into R8
    /// atlas pages at the physical size and snapped so every quad is whole physical px. A size
    /// above maxRasterPx, or a glyph too big for a page, is rasterized smaller and its quad scaled
    /// up. `size`, `lineCount` and `elided` match measure() and the layout.
    GlyphRun shape(std::string_view utf8, std::string_view family, float size, float scale,
                   const TextOptions& opts) override;
    /// Evicts at frame start when the atlas holds more than `maxPages` pages (see above);
    /// otherwise does nothing.
    void beginFrame() override;

    /// The atlas pages (R8 textures registered with the Context), in creation order.
    std::size_t pageCount() const;
    std::span<const TextureId> pages() const;
    /// Rasterized glyph variants held (face, glyph, size and subpixel position).
    std::size_t cachedGlyphCount() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// Creates a FontSystem, makes it `ctx`'s font provider (owned by the Context) and returns it.
/// The returned reference dangles once the Context drops this FontSystem: after
/// Context::setFontProvider, a second install(), or the Context's destruction.
FontSystem& install(Context& ctx, FontSystemOptions opts = {});

}  // namespace wb::text
