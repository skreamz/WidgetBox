#pragma once

#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "widgetbox/color.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/geometry.hpp"

namespace wb {

enum class Align;  // widget.hpp: Start, Center, End, Fill
class Context;
class FontProvider;

/// @addtogroup text
/// @{

/// The largest letter spacing, in layout units, either way: TextOptions::letterSpacing and
/// Style::letterSpacing are clamped to [-kMaxLetterSpacing, kMaxLetterSpacing].
inline constexpr float kMaxLetterSpacing = 1000;

/// The direction a paragraph of text reads in: where its first word stands, and in which order runs
/// of the other direction follow each other. The letters themselves always read as their script does.
enum class TextDirection : std::uint8_t {
    Auto,         ///< the direction of the paragraph's first letter that has one; without one, left to right
    LeftToRight,  ///< left to right, whatever the text holds (a file path, a code)
    RightToLeft,  ///< right to left, whatever the text holds
};

/// `text` between two invisible marks that keep it left to right inside Arabic or Hebrew text, and
/// keep its letters from changing the order of the text around it. For a sum, a score or a phone
/// number, whose signs would otherwise trade places:
/// @code
/// label.setText("\u0627\u0644\u0646\u062A\u064A\u062C\u0629 " + wb::keepLeftToRight("3 - 1 = 2"));
/// @endcode
/// It suits a piece of a larger text, and a whole text whose widget reads right to left. When the
/// widget shows nothing but such text, setTextDirection(TextDirection::LeftToRight) on it is enough,
/// and leaves the text as it is. Neither keeps the order of signs beside a Hebrew or Arabic letter inside
/// the piece itself.
///
/// For text that is shown, such as a label's: don't use it for the text of a field, or for text that is
/// parsed or compared later. The marks (U+2066 and U+2069) take no room, but they are part of the text: a
/// copy, a search and a maximum length see them, and Backspace deletes them one by one.
///
/// Each line gets its own pair, with the line breaks outside, and an empty line gets none. A line ends at any
/// of Unicode's line and paragraph ends, a lone "\r" or U+2028 too. Isolates left open in a line (U+2066 to
/// U+2068) are closed at its end, and closing marks (U+2069) without an opening are dropped, so no mark in
/// the text reaches past it. Everything else stays, invalid bytes too. The older marks U+202A to U+202E also
/// stay, and still turn the order inside the piece. A line that is already kept left to right gets no
/// second pair. A tab still moves the way the paragraph reads, so columns set with tabs need the widget's
/// direction instead. Numbers in the digits U+0660 to U+0669 still follow each other from the right, as
/// Arabic writes them.
std::string keepLeftToRight(std::string_view text);

/// Finds the words in text that is written without spaces and needs a dictionary for it: Thai, Lao,
/// Khmer, Burmese and their relatives. `word` is a run of such text (at most 2048 bytes of UTF-8;
/// a longer run comes in parts). The function appends to `breaks`, which is empty, the byte offsets
/// in `word` where a new line may start, in ascending order. Offsets at or outside the run's ends,
/// inside a character or not above the one before are ignored. It may be called often, and more
/// than once for the same run, so it should be quick and always give the same answer.
using WordBreaker = std::function<void(std::string_view word, std::vector<std::uint32_t>& breaks)>;

namespace detail {
/// FontProvider::wordBreaker() for the library's own widgets, which break lines themselves.
const WordBreaker* wordBreakerOf(const FontProvider& f);
}  // namespace detail

/// Layout options. `maxWidth` is in layout units. NaN or +inf means unbounded, except that
/// with `wrap`, maxWidth <= 0 breaks the lines wherever `wrap` may and never elsewhere: one
/// unbreakable piece per line, so the text is as wide as its widest piece (its min-content width).
/// `elide` is ignored when `wrap` is set.
struct TextOptions {
    float maxWidth = std::numeric_limits<float>::infinity();
    /// Lines break by Unicode's rules (UAX #14): after spaces, hyphens, dashes and slashes, and between
    /// Chinese, Japanese and Korean characters, but never before a full stop or a closing bracket, nor
    /// inside a number. Korean words can be kept whole (keepKoreanWords). Thai, Lao, Khmer and Burmese
    /// break where Context::setWordBreaker says, else between any two characters. A piece longer than
    /// the line is cut between two characters. Spaces at a line's end take no room.
    bool wrap = false;
    bool elide = false;
    /// Layout units added after each cluster but the last on a line (negative tightens). A cluster
    /// without a width of its own (a direction mark, a joiner on its own) gets none and is passed over:
    /// the spacing goes between the ones around it. A mark on a letter is part of its cluster. A tab
    /// still advances to its tab stop. Wrapping and eliding fit the spaced text, caret stops
    /// include it, and text laid out at its own measured width still fits. NaN or an infinity
    /// counts as 0, and other values are clamped to [-kMaxLetterSpacing, kMaxLetterSpacing]. When
    /// wrapping, a cluster with its spacing never counts as narrower than nothing, so a negative
    /// spacing breaks lines as if each cluster were at least 0 wide (so it never breaks wherever it
    /// may as a width of 0 would, unless the glyphs truly overlap). A provider that does not
    /// override the FontKey calls ignores it.
    float letterSpacing = 0;
    /// A multiplier of the font's line height: the line pitch, rounded to whole physical px, with
    /// the extra room (or the overlap) split above and below each line, so the text box is
    /// lineCount pitches tall. 0, a negative value or NaN is the font's own. A provider that does
    /// not override the FontKey calls ignores it.
    float lineHeight = 0;
    /// At most this many lines; 0 or a negative count is unlimited. Without wrap, lines come from
    /// line breaks. When text was cut after the last line kept, that line ends in an ellipsis
    /// (clusters dropped from its end, as `elide` drops them, until it fits maxWidth; its cluster is
    /// the first dropped byte, the line break itself when the line ends at one). Without wrap the last
    /// line kept is also elided, as `elide` does, when it overflows maxWidth, so maxLines 1 is `elide`
    /// for one line. Other lines are elided only by `elide`. FontProvider's default measureFor and
    /// shapeFor implement it over the family-only calls, so every provider honours it.
    int maxLines = 0;
    /// Where each line sits in the laid-out width (the widest line's): Start (the default),
    /// Center or End; Fill counts as Start. Here Start is always the left and End the right: a
    /// widget turns its own alignment round for a right-to-left layout before it asks a provider.
    /// Only FontProvider::shapeRunsFor reads it: the single-run calls start every line at x 0, and widgets
    /// align those lines themselves.
    Align align{};
    /// The direction each paragraph (the text between line breaks) reads in. Auto takes it from
    /// the paragraph's own first letter that has one. It decides where a line's first word stands
    /// and where its ellipsis goes; it moves no line in the box. A provider that does not
    /// override the FontKey calls gets it in measure() and shape(), but not in caretStops().
    TextDirection direction{};
    /// All of the text reads in `direction` (Auto: left to right), whatever its letters are: a piece
    /// of a line whose order the caller has already resolved. Direction marks in it change
    /// nothing. Its glyphs sit where caretStopsFor puts them, so blanks at the end of a
    /// right-to-left piece keep their room, at its left, and count in its width.
    bool singleRun = false;
    /// With `wrap`, Korean words stay whole: a line no longer breaks between two Korean letters, nor
    /// between one and a Latin letter or a digit, only where a space or a sign allows it. Chinese and
    /// Japanese break as before, and a word longer than the line is still cut between two characters.
    /// The library's widgets, and Widget::measureText and drawText, turn it on while
    /// Context::setKeepKoreanWords is on. A provider that hands its work to another one passes it on with
    /// the rest of the options; one that breaks lines itself and does not know it ignores it.
    bool keepKoreanWords = false;
};

/// A font request: a family, and the weight and slant to pick within it. `weight` is 100 to 900
/// (400 regular, 700 bold); a provider clamps it. `family` is a view: the string it views must
/// outlive the key. FontProvider's *For calls take one; a provider that does not override them
/// ignores the weight and italic and uses the family alone.
struct FontKey {
    std::string_view family;  ///< the family name (an unknown one is the provider's default)
    int weight = 400;         ///< 100 to 900: 400 regular, 700 bold
    bool italic = false;      ///< italic (or a slanted upright face when the family has none)
    /// Equal when the family's text, the weight and the slant are.
    friend bool operator==(const FontKey&, const FontKey&) = default;
};

/// The decoration glyphs a run can be drawn from instead of the plain ones
/// (FontProvider::shapeVariantFor): each glyph stroked outward by `outline`, then blurred by
/// `blur`. Both are in layout units; 0, a negative value or NaN is none, so the default is the
/// plain glyphs. Text outlines draw the {width, 0} variant under the glyphs, and a blurred text
/// shadow draws {outline width or 0, blur}. A variant has no colour glyphs (GlyphRun::colorGlyphs):
/// an outline or a blur is made from the shape of a glyph that is a picture.
struct GlyphVariant {
    float outline = 0;  ///< how far each glyph's outline is stroked outside its edge
    float blur = 0;     ///< the blur radius (Gaussian sigma = blur / 2, as CSS text-shadow)
    /// The shapes of colour glyphs, for a paint colour: with neither an outline nor a blur, a glyph
    /// that is a picture is drawn as its shape, and the others are the plain glyphs. A text shadow
    /// without a blur asks for it when the run has colour glyphs.
    bool silhouette = false;
    /// Equal when all fields are.
    friend bool operator==(const GlyphVariant&, const GlyphVariant&) = default;
};

/// One run of rich text for FontProvider::shapeRunsFor: its text, font, size (layout units),
/// colour and underline. A run with empty `utf8` and a non-empty `inlineBox` is an inline item:
/// a box of that size (layout units) in the line, sitting on the baseline, that draws nothing
/// itself (the caller draws a prompt or an image there, at GlyphRun::inlineBoxes). The views
/// must outlive the call.
struct TextRun {
    std::string_view utf8{};        ///< the run's text (may hold line breaks)
    FontKey font{};                 ///< its font
    float size = 0;                 ///< its font size in layout units
    std::optional<Color> color{};   ///< its glyphs' colour; unset is the paint colour
    bool underline = false;         ///< underlined (GlyphRun::underlines)
    Size inlineBox{};               ///< with empty utf8: an inline item of this size
};

/// An underline of rich text (GlyphRun::underlines): a rect in the run's coordinates, drawn in
/// `color` (unset: the paint colour).
struct TextUnderline {
    Rect rect{};                  ///< relative to the text box's top-left, in layout units
    std::optional<Color> color{}; ///< the underlined run's colour
    std::uint32_t line = 0;       ///< which line it is on (an index into GlyphRun::lines)
    /// Equal when all fields are.
    friend bool operator==(const TextUnderline&, const TextUnderline&) = default;
};

/// Where an inline item of rich text was placed (GlyphRun::inlineBoxes).
struct InlineBox {
    std::size_t run = 0;  ///< the index of its TextRun in the runs given to shapeRunsFor
    Rect rect{};          ///< its box, relative to the text box's top-left, in layout units
    std::uint32_t line = 0;  ///< which line it is on (an index into GlyphRun::lines)
    /// Equal when all fields are.
    friend bool operator==(const InlineBox&, const InlineBox&) = default;
};

/// One line of a text, plain or rich (GlyphRun::lines).
struct RichLine {
    /// Its width in layout units, without the blanks at its end (those that TextOptions::singleRun keeps count).
    float width = 0;
    std::uint32_t glyphEnd = 0;  ///< the index after its last glyph; the line before ends where it starts
    bool rightToLeft = false;    ///< its paragraph reads right to left
};

/// Font metrics in layout units.
struct FontMetrics {
    float ascent = 0, descent = 0, lineHeight = 0;
};

/// `dst` rects are relative to the top-left of the text box (line 0 top), in layout units.
struct GlyphRun {
    TextureId atlas{TextureId::Invalid};
    Effect effect{Effect::Textured};
    std::vector<Rect> dst;
    std::vector<Rect> uv;
    std::vector<TextureId> pages;         ///< per glyph; empty means every glyph uses `atlas`
    /// Per glyph: byte offset of the glyph's cluster start in the input. For ligatures many bytes
    /// map to one glyph; for combining marks many glyphs map to one cluster. Spaces have no quad.
    /// The ellipsis glyph's cluster is the byte offset of the first dropped character.
    std::vector<std::uint32_t> clusters;
    Size size{};
    int lineCount = 0;
    bool elided = false;  ///< text was truncated, even if the ellipsis did not fit and was omitted
    /// Rich text only (FontProvider::shapeRunsFor), empty otherwise: per glyph, its run's colour
    /// (unset: the paint colour). Empty when no run sets a colour.
    std::vector<std::optional<Color>> colors;
    /// Rich text only: the underlines to draw (after the glyphs): one per underlined run per line, or
    /// one for each part of it when a line with right-to-left text shows the run in parts.
    std::vector<TextUnderline> underlines;
    /// Rich text only: the boxes of the inline items that were laid out (those cut by maxLines or
    /// an ellipsis are left out), in run order.
    std::vector<InlineBox> inlineBoxes;
    /// Per glyph: 1 when its texels are a picture in its own colours (an emoji, say), 0 when they are
    /// coverage for a paint colour. Empty when no glyph is a picture. Painter::glyphRun draws a picture
    /// with the alpha of the paint colour, or of the glyph's own in `colors`, and not its hue.
    std::vector<std::uint8_t> colorGlyphs;
    /// The text's lines, from the top: lineCount of them, and the last one's glyphEnd is dst.size(). A
    /// widget aligns each line with them, and shows the start of one that its box would cut. A provider of
    /// your own may leave it empty. Then plain text has each glyph in the line that the middle of its
    /// quad is in, so a mark far below its letter (a dot of an Arabic one) can move with the next line, and
    /// rich text moves as one block. One that adds or drops glyphs of another provider's run sets each
    /// glyphEnd anew, or clears this.
    std::vector<RichLine> lines;
};

/// A caret position between clusters: `byte` is a code-point boundary in the input, `x` and
/// `before` are in layout units on the same origin as GlyphRun::dst (the line's left edge at 0; but
/// see FontProvider::caretStops on blanks at a right-to-left line's end).
///
/// A place in the text where the direction changes has two places on screen: beside the text
/// after it (`x`) and beside the text before it (`before`). So has one where a number in
/// right-to-left text meets left-to-right text. Everywhere else the two are equal.
/// The cluster that starts at stop i covers the room from stops[i].x to stops[i + 1].before,
/// which is leftwards when stops[i].rtl; the clusters of a line cover it without a gap or overlap,
/// letter spacing included.
struct CaretStop {
    std::uint32_t byte;
    /// The near edge of the cluster that starts at `byte`: its left one, or its right one when
    /// `rtl`. At the last stop, where none starts, the same as `before`.
    float x;
    /// The far edge of the cluster that ends at `byte`: its right one, or its left one when it reads
    /// right to left. At the first stop, where none ends, the same as `x`. NaN, which only a
    /// provider that does not know this field leaves, means `x`.
    float before = std::numeric_limits<float>::quiet_NaN();
    /// Whether the cluster that starts at `byte` reads right to left (at the last stop, the one that
    /// ends there).
    bool rtl = false;
};

/// What FontProvider::trimMemory freed: glyph atlas pages and their CPU bytes. FontSystem counts a
/// page of colour glyphs as four, as it has four bytes a texel.
struct FontTrim {
    std::size_t pages = 0, bytes = 0;
};

/// Text measuring and shaping seam. `size` (the font size) is in layout units; `scale` is the
/// painter scale (dpiScale * userScale), so the physical size is size * scale and an
/// implementation can rasterize at it. All returned geometry stays in layout units.
/// The four pure virtuals take a family name. The *For calls (metricsFor, measureFor, shapeFor,
/// caretStopsFor) take a FontKey, which adds a weight and a slant; the library calls those. Their
/// defaults call the family-only versions, so a provider that implements only those still works:
/// it ignores FontKey::weight and FontKey::italic, and TextOptions::letterSpacing and
/// TextOptions::lineHeight, and gets TextOptions::maxLines from a generic default built on its
/// measure() and shape() (it lays the whole text out to find the lines, so it is slower on long text
/// than a provider that lays maxLines out itself, as FontSystem does). They have their own names, not
/// overloads, so a provider that overrides the family-only calls hides nothing and a string literal
/// never matches two calls.
/// Style's text decorations (Style::textOutline and Style::textShadow) need stroked and blurred
/// glyphs, which a provider offers through shapeVariantFor. The default offers none: then a text
/// shadow is the plain glyphs drawn again at its offset (its blur is ignored) and a text outline
/// is not drawn. FontSystem offers both.
class FontProvider {
public:
    virtual ~FontProvider() = default;
    /// The ascent, descent and line height of `family` at `size`.
    virtual FontMetrics metrics(std::string_view family, float size, float scale) = 0;
    /// The size of the laid-out text, the GlyphRun::size shape() would give, without building
    /// its glyphs.
    virtual Size measure(std::string_view utf8, std::string_view family, float size, float scale,
                         const TextOptions& opts) = 0;
    /// Lays out `utf8` and returns its glyph quads, ready to draw.
    virtual GlyphRun shape(std::string_view utf8, std::string_view family, float size, float scale,
                           const TextOptions& opts) = 0;
    /// Caret positions in one line of `utf8` (no wrapping; a newline is treated as any other
    /// control character). Stops are strictly ascending by byte: the first is byte 0, the last is
    /// byte utf8.size(), and every stop is on a code-point boundary. `x` includes trailing spaces
    /// and tabs: at the end of a right-to-left line these stand at its left, from x 0, where shape()
    /// leaves them out and starts the last word at 0 (unless TextOptions::singleRun). A provider
    /// that places right-to-left text fills CaretStop::before and CaretStop::rtl; one that leaves
    /// them out has a line in one direction, whose stops ascend or descend. Empty text gives
    /// {{0, 0}}; a size or scale that is not a positive finite number gives the same bytes with
    /// every x 0.
    virtual std::vector<CaretStop> caretStops(std::string_view utf8, std::string_view family, float size,
                                              float scale) = 0;
    /// metrics() for a font with a weight and a slant. The default ignores them:
    /// metrics(font.family, size, scale).
    virtual FontMetrics metricsFor(const FontKey& font, float size, float scale) {
        return metrics(font.family, size, scale);
    }
    /// measure() for a font with a weight and a slant. The default ignores them, and
    /// opts.letterSpacing and opts.lineHeight: measure(utf8, font.family, size, scale, opts), with
    /// opts.maxLines applied from shape(), measure() and metrics() calls (see shapeFor).
    virtual Size measureFor(std::string_view utf8, const FontKey& font, float size, float scale,
                            const TextOptions& opts);
    /// shape() for a font with a weight and a slant. The default ignores them, and
    /// opts.letterSpacing and opts.lineHeight: shape(utf8, font.family, size, scale, opts), with
    /// opts.maxLines applied from shape(), measure() and metrics() calls. It lays out the whole text,
    /// keeps the glyphs of the lines before the last one shown, and shapes that line alone (elided, plus
    /// an ellipsis when text was cut) in its place. The lines must be metrics().lineHeight apart, with
    /// GlyphRun::lines or without: it counts them by measure()'s height and puts the last one there.
    /// GlyphRun::lines says which line a glyph is in; without them the height of its quad does.
    virtual GlyphRun shapeFor(std::string_view utf8, const FontKey& font, float size, float scale,
                              const TextOptions& opts);
    /// caretStops() for a font with a weight and a slant, laid out with `opts` (only the fields
    /// that move a caret are read: letterSpacing, direction and singleRun; wrapping and eliding
    /// never apply). The default ignores the weight, the slant and `opts`:
    /// caretStops(utf8, font.family, size, scale).
    virtual std::vector<CaretStop> caretStopsFor(std::string_view utf8, const FontKey& font, float size,
                                                 float scale, const TextOptions& opts) {
        static_cast<void>(opts);
        return caretStops(utf8, font.family, size, scale);
    }
    /// Lays out rich text: `runs` one after another in lines, each run in its own font, size and
    /// colour, with inline items (TextRun::inlineBox) as boxes in the line. `opts` applies to the
    /// whole: wrapping breaks lines as shapeFor does for the same text in one run, an item counting as
    /// U+FFFC (a line may start before and after it), except that tab stops count from the start of the
    /// tab's run and not of its line. A line break in any run starts a new line, each line is placed by
    /// `opts.align` in the widest line's width, and `opts.maxLines` and `opts.elide` end the last line
    /// shown with an ellipsis (in the font of that line's last text run) as shapeFor does.
    /// letterSpacing goes after every cluster with width and every item but the last on a line. A line
    /// is as tall as its tallest run (each run's line height, times opts.lineHeight when set, with the
    /// extra split above and below as shapeFor does), its items (which sit on the baseline) and its ellipsis.
    /// Clusters are byte offsets into the runs' texts laid end to end. Lines break, and an ellipsis
    /// cuts, only between glyph clusters, never inside a ligature. Each line is in reading order, as
    /// shapeFor orders the same text in one run: `opts.direction`, and with Auto the first letter that
    /// has a direction, is the paragraph's over all of its runs, an item counts as a neutral character
    /// (U+FFFC) there, and an ellipsis is at the left of a right-to-left line. A run can so be shown in
    /// parts, with other runs between them. Each glyph's colour is in GlyphRun::colors, and underlines
    /// and item boxes in GlyphRun::underlines and GlyphRun::inlineBoxes. The default lays each run out
    /// with caretStopsFor, shapeFor and metricsFor (so a provider that implements only the family-only
    /// calls gets rich text too), and breaks the lines from those caret stops. In a paragraph with
    /// right-to-left text it asks for each part of a run that reads one way alone, with
    /// TextOptions::singleRun; a provider that ignores that and shows such a part in several directions
    /// has it placed whole, in one line. FontSystem overrides it, shaping each run once and placing
    /// every glyph at its final position, with the same line breaks; it also joins Arabic letters over
    /// the edges of runs, which the default cannot.
    virtual GlyphRun shapeRunsFor(std::span<const TextRun> runs, float scale, const TextOptions& opts);
    /// shapeRunsFor() with every glyph drawn from its `variant`, as shapeVariantFor is to shapeFor:
    /// the same layout, with the bigger decoration quads. The default lays the runs out as
    /// shapeRunsFor's default does, taking each run's glyphs from shapeVariantFor, and returns
    /// nullopt when that does (the provider has no variant glyphs).
    virtual std::optional<GlyphRun> shapeRunsVariantFor(std::span<const TextRun> runs, float scale,
                                                        const TextOptions& opts, const GlyphVariant& variant);
    /// shapeFor() with every glyph drawn from its `variant` (stroked, blurred, or both) instead of
    /// the plain glyph: the same layout, size, lineCount, elided and clusters as shapeFor with the
    /// same arguments, but quads that cover the bigger decoration bitmaps (a glyph with no plain
    /// bitmap, such as a space, has no variant either). A provider that fills GlyphRun::lines in
    /// shapeFor fills them here too, with a glyphEnd for the quads of this run: without them the
    /// decoration of a low mark can leave its letter. Its glyph data follows atlasGeneration as
    /// shapeFor's does. nullopt when the provider has no such glyphs, which the default always
    /// returns; a provider that renders outlines and blurs overrides it.
    virtual std::optional<GlyphRun> shapeVariantFor(std::string_view utf8, const FontKey& font, float size,
                                                    float scale, const TextOptions& opts,
                                                    const GlyphVariant& variant) {
        static_cast<void>(utf8);
        static_cast<void>(font);
        static_cast<void>(size);
        static_cast<void>(scale);
        static_cast<void>(opts);
        static_cast<void>(variant);
        return std::nullopt;
    }
    /// Changes whenever glyph data that an earlier GlyphRun references was recycled (atlas
    /// eviction, or a page trimMemory dropped). A widget that caches a GlyphRun must re-shape
    /// when this changes. 0 for a provider whose glyph data never moves. Key such a cache on the
    /// provider and this value together, never on the value alone: another provider (after
    /// Context::setFontProvider) may report the same number.
    virtual std::uint64_t atlasGeneration() const { return 0; }
    /// Changes whenever the provider's set of faces changes (FontSystem::addFont), which can
    /// change what any text measures. A widget that caches a measurement must measure again
    /// when this changes. 0 for a provider whose faces never change. As with atlasGeneration,
    /// key such a cache on the provider and this value together.
    virtual std::uint64_t fontsGeneration() const { return 0; }
    /// Called by Context::render() before painting any window. Not called while the context is
    /// suspended or device-lost, because no frame is painted then. Glyph data referenced by an
    /// earlier frame may be recycled here and in trimMemory (between frames) only.
    virtual void beginFrame() {}
    /// Called by Context::trimMemory (host thread, between frames, never inside a frame) to
    /// free glyph data it can rebuild. `inUse` is every texture id the last painted frame of
    /// every window draws from (sorted, no duplicates): glyph data on those textures must stay
    /// where it is, so that frame can be drawn again unchanged. A provider that frees anything
    /// must change atlasGeneration(). The default frees nothing.
    virtual FontTrim trimMemory(std::span<const TextureId> inUse) {
        static_cast<void>(inUse);
        return {};
    }

    /// Gives the provider the app's word breaker (see WordBreaker), or takes it away with an empty
    /// function. Apps call Context::setWordBreaker, which calls this on the Context's provider.
    /// A provider that hands its work to another one has a function of its own, which the other never
    /// sees unless it is passed on (see wordBreaker). `words` may set another one while it runs, which
    /// counts from the next run of text on.
    void setWordBreaker(WordBreaker words);
    /// Changes with every setWordBreaker, after which wrapped text can break elsewhere. Key a cache of
    /// laid out text on it, as on fontsGeneration.
    std::uint64_t wordBreakerGeneration() const { return wordsGeneration_; }

protected:
    /// The app's word breaker, or null without one: for a provider that breaks lines itself, or that
    /// hands the work to another provider. That one must be given it before it lays text out, with
    /// `inner.setWordBreaker(wordBreaker() ? *wordBreaker() : WordBreaker{})` whenever
    /// wordBreakerGeneration() has changed. Calling it throws nothing of what the app's function throws:
    /// that run is broken as without a word breaker, and the exception leaves the Context::update() whose
    /// layout asked, else the next one. Good until the next setWordBreaker.
    const WordBreaker* wordBreaker() const;

private:
    friend class Context;
    /// @cond WB_INTERNAL
    friend const WordBreaker* detail::wordBreakerOf(const FontProvider& f);
    /// @endcond
    /// What the word breaker threw first since the last call, or null.
    std::exception_ptr takeWordBreakerError();
    /// Whether the app's function is running now.
    bool wordBreakerRuns() const;

    struct Words;
    std::shared_ptr<Words> words_;
    std::uint64_t wordsGeneration_ = 0;
};

/// Deterministic test font: each code point advances 0.6 * size, lines are 1.2 * size tall
/// (ascent 0.8, descent 0.2), atlas TextureId{1}, every glyph uv {0, 0, 1, 1}. Spaces have no
/// quad. A tab is blank and advances to the next multiple of four cells strictly greater than the
/// pen x, measured from the line start; other control characters (Cc) and direction marks (U+200F,
/// say) have no advance and no quad, as with FontSystem. The ellipsis is one cell. There is a caret
/// stop at every code point. Right-to-left text takes its place by the same rules as with
/// FontSystem, a cell per code point, but nothing is joined or mirrored. Lines break as with
/// FontSystem, never inside a character. caretStopsFor asks
/// caretStops, which a subclass may override, unless TextOptions::direction or
/// TextOptions::singleRun changes the order of the text.
class MonoTestFont : public FontProvider {
public:
    FontMetrics metrics(std::string_view family, float size, float scale) override;
    Size measure(std::string_view utf8, std::string_view family, float size, float scale,
                 const TextOptions& opts) override;
    GlyphRun shape(std::string_view utf8, std::string_view family, float size, float scale,
                   const TextOptions& opts) override;
    std::vector<CaretStop> caretStops(std::string_view utf8, std::string_view family, float size,
                                      float scale) override;
    std::vector<CaretStop> caretStopsFor(std::string_view utf8, const FontKey& font, float size, float scale,
                                         const TextOptions& opts) override;
};

/// @}

}  // namespace wb
