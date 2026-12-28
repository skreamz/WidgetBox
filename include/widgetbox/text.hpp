#pragma once
/// @file
/// widgetbox::text: real text (FreeType + HarfBuzz) as an opt-in add-on to widgetbox::core.
/// No FreeType or HarfBuzz header is included here: FontSystem keeps them behind a pimpl.
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/font.hpp"

namespace wb::text {

namespace detail {
struct SystemFonts;
}

/// @addtogroup text
/// @{

/// The embedded Inter 4.1 faces (SIL OFL 1.1, see third_party/inter/OFL.txt).
std::span<const std::byte> interRegular();
std::span<const std::byte> interSemiBold();

/// `pageSize` is clamped to [32, 8192], `maxPages` to >= 1 and `maxRasterPx` to [8, 1024].
struct FontSystemOptions {
    int pageSize = 1024;
    int maxPages = 4;
    float maxRasterPx = 256;
    /// Register "Inter" (faces 0 and 1: Regular, and SemiBold as its weight 600) and
    /// "Inter SemiBold" (face 1).
    bool embeddedInter = true;
};

/// One shaped glyph. `advance`, `dx` and `dy` are in layout units; `dy` is y-down (HarfBuzz's
/// y offset negated). `face` is the index that FontSystem::addFont and the like returned (or 0/1 for
/// the embedded Inter faces). `cluster` is the byte offset of the glyph's cluster in the input.
struct ShapedGlyph {
    int face;
    std::uint32_t glyph;
    std::uint32_t cluster;
    float advance, dx, dy;
};

/// FreeType + HarfBuzz font provider. A family is a fallback chain of faces, and the fallback fonts
/// (addFallbackFont) follow it, whatever the family. Its first face that is not an emoji font is
/// the primary (line metrics, .notdef); glyphs it lacks are reshaped with the next face, and so
/// on, per cluster (a base plus its marks). A cluster no face covers whole goes to the first face
/// that covers its base (a mark that face lacks shows as its .notdef); a base no face covers
/// shows the primary's .notdef. A tab is blank and advances to the next multiple of four space
/// advances (the first face in the chain that has a space) strictly greater than the pen x,
/// measured from the edge the line starts at (its right one in a right-to-left paragraph); other
/// control characters (Cc) have no advance and no quad.
/// An unknown family uses the default family, which is the first family added.
///
/// Weight and slant (FontKey, the *For calls; the family-only calls ask for 400 upright):
/// - Each face's weight and italic come from its OS/2 table (usWeightClass; the italic or oblique
///   bit of fsSelection). A face without the table is 400 and upright.
/// - Only the faces of one design family compete: those whose own family name (the font's name
///   table: the typographic family, name ID 16, else the family, ID 1, case ignored) is that of the
///   family's first face added. A first face that names no family is a group of its own. Faces of
///   other design families (an icon font, a CJK fallback) are never promoted: they stay fallbacks,
///   in the order added, whatever weight or slant is asked for.
/// - Within that group a request picks a face by CSS font matching: the faces of the requested
///   slant if the group has any, else all of them; among those the nearest weight (asked for 400
///   to 500: up to 500 first, then lighter, then heavier; below 400: lighter first; above 500:
///   heavier first). Every group face of that weight and slant leads the chain in the order added;
///   the family's other faces follow in the order added, as fallbacks. So a family of a SemiBold
///   face then a Regular face of the same design leads with the Regular face when asked for 400.
/// - What a face lacks is synthesised, deterministically: a face lighter than 600 asked for 600 or
///   more is emboldened by (weight - face weight) / 300 / 24 em in x and y (1/24 em from 400 to
///   700), which widens its advances by as much; an upright face asked for italic is slanted
///   12 degrees. Line metrics never change. Glyphs are cached per synthesis.
/// - So a family of regular upright faces asked for 400 upright is its chain as always.
///
/// Direction (UAX #9): each paragraph finds its own from its first letter that has one, unless
/// TextOptions::direction gives it, and each line shows its words in reading order, so a number, a
/// bracket or an English name stands where it should in a Hebrew or Arabic sentence. Lines are
/// broken in text order and each is then ordered on its own. An ellipsis goes at the end of the
/// paragraph's side: at the left of a right-to-left line. Lines still start at x 0 whatever their
/// direction. Direction marks (U+200E, U+200F and the like) are obeyed and invisible.
///
/// TextOptions::letterSpacing, lineHeight and maxLines are laid out natively by measureFor,
/// shapeFor and caretStopsFor (letterSpacing only there), as TextOptions describes them.
/// Must not outlive the Context it was created with: its destructor destroys the atlas pages
/// through the Context, then its HarfBuzz and FreeType objects. Not thread-safe: use it from the
/// UI thread only (shaping mutates per-face HarfBuzz state).
///
/// Emoji: each character (UAX #29) goes to a font that suits it.
/// - One that is an emoji by default, or that asks to be one with U+FE0F, comes from the first font of the
///   chain that has it in colour. So does a flag, one with a skin tone, a keycap, and emoji joined by
///   U+200D: as one glyph from a font that has them so, else in parts, each in colour where a font has it.
///   Without such a font it is a character as any other.
/// - One that asks to be plain (U+FE0E), or is by default (U+2764, a heart), comes from a font without colour
///   where one has it. Digits, '#' and '*' are such characters, except in a keycap.
/// - Weight and slant make no difference to that. An emoji font is one with colour glyphs that has U+1F600 or
///   no letter A. It may stand first in a family: letters, digits, blanks and line metrics come from the
///   other fonts of the chain, and a weight is chosen among those.
/// The library has no emoji font of its own: see addSystemEmoji and addFallbackFontFile.
///
/// Colour glyphs: any font of the chain may have them. A glyph is drawn from the first of these
/// that its font has for it: COLR version 1, COLR version 0, a PNG of sbix or of CBDT, its plain
/// outline. An `SVG ` table is not supported: a visible character that has nothing else is missing.
/// - The text's colour does not tint them (GlyphRun::colorGlyphs), only its alpha counts. An outline
///   and a shadow have the picture's shape in their own colour.
/// - COLR takes palette 0. Its entry for the text's colour (0xFFFF) is mid grey, 0x808080, as one
///   picture serves text of every colour.
/// - A PNG comes from the smallest strike that is not smaller than the text, else from the largest,
///   and is scaled to the size by averaging areas. Its place and advance are the font's.
/// - There is one picture per size, on whole px, and none is emboldened or slanted: neither widens its
///   advance.
/// - Fonts are not trusted. Colour data that is broken or asks for too much (a PNG over 2048 x 2048 px
///   or as many in another shape, a paint graph with a loop, over 64 deep or of over 16384 paints and
///   gradient stops, over 16384 layers, outlines of very many points) counts as a glyph the font lacks,
///   and the next face is asked. So does a visible character whose picture is clear; a space with one is
///   a space. Of a glyph's strikes up to three without a picture are tried, and the bitmaps of a font
///   with over 64 strikes, or over 16384 index subtables in CBLC, are not used. A font whose glyphs have
///   cost much work and shown nothing, up to about a second of it in an optimized build, gets no more
///   tries: its colour glyphs not seen until then count as glyphs it lacks.
/// - COLR needs HarfBuzz's raster library, which the fetched HarfBuzz has. Built with another HarfBuzz
///   without it (14.5 or later), WidgetBox draws no COLR glyphs, and the next face is asked for them.
///
/// Atlas lifecycle:
/// - Glyphs are on R8 pages (coverage), pictures on RGBA8 pages of their own. An RGBA8 page has four
///   times the bytes and counts as four pages in pageCount() and in trimMemory(). Text without colour
///   glyphs opens none. The first RGBA8 page does not count against `maxPages`, so that an emoji
///   takes no room from text; each further one counts as four.
/// - Glyphs are cached by physical px, so a dpi or userScale change rasterizes new entries; the
///   old ones stay until the next eviction.
/// - Within a frame the atlas only appends pages, so `maxPages` is a soft limit there: a glyph
///   already queued in this frame's DrawList is never moved, evicted or overwritten.
/// - Eviction happens only at frame start, in beginFrame() (called by Context::prepareFrame(), or
///   by Context::render() when no frame was prepared): if more than effectiveMaxPages() pages
///   exist, counted so, the glyph cache is cleared and every page but the first R8 one is destroyed (that one
///   is re-zeroed), and atlasGeneration() increases by one.
///   A host that paints with Context::paintWindow alone (no Context::render or prepareFrame)
///   should call `ctx.fonts().beginFrame()` at the start of each frame, or it never evicts.
/// - Eviction is all-or-nothing, so the limit adapts instead of thrashing: when the frame that
///   followed an eviction (and so began on one empty page) alone filled more pages than the
///   limit, the next beginFrame raises the limit to that page count, at most 4 * `maxPages`,
///   instead of evicting again. The limit never falls back. A frame that needs more than
///   4 * `maxPages` pages still evicts every frame: raise `maxPages` or `pageSize` then.
///   Large colour glyphs need that soonest, as each further page of them counts as four: with a
///   `maxPages` of 2, an emoji in eight sizes from 200 px up in one frame does.
///   Memory: a page is pageSize^2 bytes in the Context's registry plus the same on the GPU,
///   so with the defaults (1024, 4) the cap of 16 pages can hold about 32 MiB (16 MiB CPU +
///   16 MiB GPU), and 8 MiB more with colour glyphs, until the Context or the FontSystem goes.
/// - Pages are ordinary Context textures, so suspend/resume and device loss re-upload them from
///   the registry.
/// - Context::trimMemory drops the pages no glyph of the last painted frame uses (see
///   trimMemory below): unlike eviction, the pages in use and their glyphs stay.
///
/// Deferred: SDF/MSDF glyphs for scalable UI, variable font axes.
class FontSystem final : public FontProvider {
public:
    explicit FontSystem(Context& ctx, FontSystemOptions opts = {});
    ~FontSystem() override;
    FontSystem(const FontSystem&) = delete;
    FontSystem& operator=(const FontSystem&) = delete;

    /// Copies `data` and appends the face to `family`'s chain. Returns the face index, or -1 if
    /// FreeType or HarfBuzz rejects the data. A face added increases fontsGeneration() by one.
    int addFont(std::string_view family, std::span<const std::byte> data);
    /// addFont() for a font that serves every family there is or will be, the default one too: for the
    /// letters of another script, or emoji. The fallback fonts come after a family's own faces, in the order
    /// added, whatever weight or slant is asked for. hasFamily() does not count them.
    int addFallbackFont(std::span<const std::byte> data);
    /// addFont() for a font file, which is mapped into memory (read-only) rather than copied, where the
    /// platform can. `faceIndex` is the face's place in a collection (.ttc). Returns -1 also for a file that
    /// cannot be read and for a face that is not in it. The file is in use until the FontSystem goes and must
    /// not change: cut short, it can end the process. Deleting it, or renaming another over it, is fine, but
    /// Windows may refuse both. An Android `content://` address is not a file.
    int addFontFile(std::string_view family, const std::filesystem::path& file, int faceIndex = 0);
    /// addFallbackFont() for a font file, read as addFontFile() reads it.
    int addFallbackFontFile(const std::filesystem::path& file, int faceIndex = 0);
    /// Whether `family` has a face (added, or one of the embedded Inter families). An unknown
    /// family falls back to the default one when shaping; this tells them apart.
    bool hasFamily(std::string_view family) const;

    /// Shapes one line (no wrapping, no newline handling). Glyphs come as shown, from left to right:
    /// the line is ordered by UAX #9 in the direction of its first letter that has one, so "a <shin>
    /// 12" gives a, 1, 2, shin and "<shin> a" gives a, shin. Blanks at its end stand at the end of that
    /// direction (at the left when it is right to left). Empty if scale or size * scale is not a
    /// positive finite number, or if the family chain has no faces. px is clamped to 8192.
    std::vector<ShapedGlyph> shapeLine(std::string_view utf8, std::string_view family, float size, float scale);

    /// metricsFor(FontKey{family}, size, scale).
    FontMetrics metrics(std::string_view family, float size, float scale) override;
    /// The picked face's line metrics (see above), never changed by synthesis.
    FontMetrics metricsFor(const FontKey& font, float size, float scale) override;
    /// measureFor(utf8, FontKey{family}, size, scale, opts).
    Size measure(std::string_view utf8, std::string_view family, float size, float scale,
                 const TextOptions& opts) override;
    /// The size shapeFor() would give, without rasterizing its glyphs.
    Size measureFor(std::string_view utf8, const FontKey& font, float size, float scale,
                    const TextOptions& opts) override;
    /// One quad per visible glyph (blank glyphs such as spaces get none), rasterized into
    /// atlas pages at the physical size and snapped so every quad is whole physical px. A size
    /// above maxRasterPx, or a glyph too big for a page, is rasterized smaller and its quad scaled
    /// up. Colour glyphs are marked in GlyphRun::colorGlyphs. `size`, `lineCount` and
    /// `elided` match measure() and the layout.
    GlyphRun shape(std::string_view utf8, std::string_view family, float size, float scale,
                   const TextOptions& opts) override;
    /// shape() in the face `font` picks, synthesised as needed (see above). shape() is
    /// shapeFor(utf8, FontKey{family}, size, scale, opts).
    GlyphRun shapeFor(std::string_view utf8, const FontKey& font, float size, float scale,
                      const TextOptions& opts) override;
    /// shapeFor() drawn from stroked and blurred glyphs. The outline is the glyph outline stroked
    /// with round joins, outside border only, at variant.outline * scale physical px; the blur is
    /// a separable Gaussian (sigma = radius / 2) of that coverage at variant.blur * scale
    /// physical px, padded so nothing is cut. Both are quantised to 1/4 physical px and capped at
    /// 128 physical px, and the bitmaps are cached in the glyph atlas beside the plain glyphs (the
    /// same eviction and atlasGeneration rules). A colour glyph's variants are made from the alpha of
    /// its picture, grown by the outline with round corners. A variant of {0, 0} is shapeFor's run. Never
    /// nullopt.
    std::optional<GlyphRun> shapeVariantFor(std::string_view utf8, const FontKey& font, float size, float scale,
                                            const TextOptions& opts, const GlyphVariant& variant) override;
    /// Rich text (FontProvider::shapeRunsFor): each run's text between line breaks is shaped once
    /// in the face its FontKey picks, the lines are broken from the same caret stops
    /// caretStopsFor gives (so the lines break exactly where FontProvider's default breaks them),
    /// and every glyph is rasterized at its final position, at quarter-px precision as shapeFor
    /// places glyphs. In a paragraph with right-to-left text a run is shaped in the parts that read
    /// one way, each seeing the text around it, so Arabic letters join from one run to the next.
    GlyphRun shapeRunsFor(std::span<const TextRun> runs, float scale, const TextOptions& opts) override;
    /// shapeRunsFor() drawn from stroked and blurred glyphs, as shapeVariantFor is to shapeFor.
    /// Never nullopt.
    std::optional<GlyphRun> shapeRunsVariantFor(std::span<const TextRun> runs, float scale, const TextOptions& opts,
                                                const GlyphVariant& variant) override;
    /// Caret stops from the same shaping as shapeLine: one at the start of each character, as Unicode
    /// defines them (UAX #29 extended grapheme clusters: an emoji with its skin tone, a flag, an Indian
    /// syllable). The k characters of a ligature split its advance evenly. CaretStop::before and
    /// CaretStop::rtl are always filled. Letter spacing belongs to the cluster it follows in reading
    /// order, and where the direction changes to the one on the side the paragraph starts at, so the
    /// clusters' boxes touch. A mark after a tab or a control character has no stop of its own, as it
    /// is drawn with that one. A code point that continues a character has a stop where it reads in the
    /// other direction than the character or stands apart from it.
    std::vector<CaretStop> caretStops(std::string_view utf8, std::string_view family, float size,
                                      float scale) override;
    /// caretStops() in the face `font` picks. caretStops() is caretStopsFor(utf8, FontKey{family},
    /// size, scale, {}).
    std::vector<CaretStop> caretStopsFor(std::string_view utf8, const FontKey& font, float size, float scale,
                                         const TextOptions& opts) override;
    /// Raises the page limit or evicts at frame start (see above); otherwise does nothing.
    void beginFrame() override;
    /// Destroys the atlas pages whose ids are not in `inUse` (the textures the last painted
    /// frame draws from) and forgets their glyphs; the kept pages and their glyphs stay where
    /// they are. When it drops a page, atlasGeneration() increases by one. Returns the pages
    /// dropped and their CPU bytes (pageSize^2 each, and an RGBA8 page is four). It may drop every page: the next glyph
    /// opens a new one. The colour picture that each font may keep decoded (up to 1 MB) goes too, uncounted.
    FontTrim trimMemory(std::span<const TextureId> inUse) override;
    /// The number of evictions and trims that dropped a page so far.
    std::uint64_t atlasGeneration() const override;
    /// The number of faces added so far: by addFont, addFallbackFont, their file forms and addSystemEmoji.
    std::uint64_t fontsGeneration() const override;
    /// The page limit eviction uses now: `maxPages`, or more once a frame alone needed more
    /// (at most 4 * `maxPages`). It counts as pageCount() does, but without the first RGBA8 page.
    std::size_t effectiveMaxPages() const;

    /// The size of the atlas in pages of pageSize^2 bytes: an RGBA8 page of colour glyphs counts as four.
    std::size_t pageCount() const;
    /// The atlas pages (R8 and RGBA8 textures registered with the Context), in creation order.
    std::span<const TextureId> pages() const;
    /// Rasterized glyph variants held (face, glyph, size and subpixel position).
    std::size_t cachedGlyphCount() const;

private:
    /// @cond WB_INTERNAL
    friend struct detail::SystemFonts;
    /// @endcond
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// Creates a FontSystem, makes it `ctx`'s font provider (owned by the Context) and returns it.
/// The returned reference dangles once the Context drops this FontSystem: after
/// Context::setFontProvider, a second install(), or the Context's destruction.
FontSystem& install(Context& ctx, FontSystemOptions opts = {});

/// The FontSystem that is `ctx`'s font provider now, to add fonts to: the one that wb::App installs, say, or
/// that install() put there. Null when the provider is another one (the default MonoTestFont, or one of the
/// app's own, also one that hands its work to a FontSystem). The pointer dangles as install()'s reference does.
FontSystem* installed(Context& ctx) noexcept;

/// Adds the system's emoji font to `fonts` as a fallback font (FontSystem::addFallbackFontFile), so that every
/// family shows emoji in colour, and returns whether it has one now. Call it once, when the app starts: it
/// looks for the file each time until it has found one, and does nothing after that.
///
/// It looks for Segoe UI Emoji in the Windows fonts folder, Apple Color Emoji in /System/Library/Fonts, Noto
/// Color Emoji or the phone's own in Android's /system/fonts, and on Linux for the font that fontconfig names
/// (loaded when it is there), then in the usual folders. The file is mapped, not copied, and is taken only when
/// U+1F600 can be drawn from it in colour. On Windows that takes HarfBuzz's raster library (see FontSystem).
///
/// False: nothing was added. The system has no such font, does not let apps read it, or has it in a form that
/// is not drawn, which may be so on iPhones. Ship a font then and add it with FontSystem::addFallbackFont.
/// Never throws for a missing or broken font.
bool addSystemEmoji(FontSystem& fonts);

/// @}

}  // namespace wb::text
