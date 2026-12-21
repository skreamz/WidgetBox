# Gap batch 3 (text styling) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Gaps 10, 13, 16, 19, 20 and 44: font weight, italic, line height and letter spacing; text outline and shadow; Label maxLines; rich text; Counter decimals and time; theme-change notification.

**Architecture:** New Style and StylePatch fields parsed from themes; a FontKey and run-based extension of FontProvider whose defaulted virtuals keep custom providers compiling; FontSystem face selection and synthesis; glyph-cache variants for outline and blur; RichText on Label; Counter formatting; a Context signal plus a Widget virtual for theme changes.

**Tech Stack:** C++23, FreeType, HarfBuzz, SDL3, doctest, CMake/ninja.

**Spec:** docs/superpowers/specs/2026-12-20-gaps-b3-text-styling-design.md

## Global Constraints

- **Additive:** text that sets none of the new properties must measure and paint exactly as before. The existing text tests and golden images stay unchanged.
- **The FontProvider seam:** every new virtual has a default body that falls back to today's calls. A provider that overrides only today's pure virtuals compiles and works.
- **Bounds:**
  - fontWeight is clamped to [100, 900];
  - lineHeight <= 0 or NaN means the font default;
  - NaN letterSpacing counts as 0;
  - an outline width <= 0 or NaN means none;
  - a blur < 0 or NaN counts as 0;
  - decimals are clamped to [0, 6].
- **Decorations** never change measured sizes.
- **Docs:** every public name is documented (docs check), and theme properties are documented in the theming guide.
- **CI traps:**
  - no implicit int-to-float conversions;
  - no `std::map::at` with a string_view key;
  - no `%zu` in SDL_Log;
  - no range-for over a member of a temporary;
  - -Wshadow.

## Review Focus

1. Changing weight, italic, outline or blur on a widget mid-run must not reuse a stale cached GlyphRun or measurement (cache keys include every new field).
2. A font with no OS/2 table, a family with only a bold face asked for regular, and italic asked of a family with no italic face: the selection and synthesis are deterministic.
3. Markup edge cases: unclosed tags, a close tag without its open tag, nested colours, a bad colour value, `[[`, and an unknown prompt name. All render as text and never crash or drop characters.
4. maxLines with one word longer than the line, with an empty string, and combined with rich spans and inline items.
5. themeChanged emitted while a handler calls setTheme again: one emission per update, no recursion.

---

### Task 1: Style, StylePatch and theme properties

**Files:** include/widgetbox/theme.hpp, the theme parser (src/core/theme_file*.cpp or wherever properties are parsed), docs/guides/theming.md, tests/core/test_theme_*.cpp.

**Produces:**
- Style and StylePatch fields: `int fontWeight = 400; bool fontItalic = false; float lineHeight = 0; float letterSpacing = 0; std::optional<TextOutline> textOutline; std::optional<TextShadow> textShadow;`, with StylePatch using optionals as its other fields do.
- `struct TextOutline { float width = 1; Color color; };`
- `struct TextShadow { Vec2 offset{1, 1}; float blur = 0; Color color; };`
- Theme properties: `font-weight` (100–900, normal = 400, bold = 700), `font-style` (normal | italic), `line-height`, `letter-spacing`, `text-outline: <width> <color>`, `text-shadow: <x> <y> [blur] <color>`, and `none` for the last two.
- Style transitions: colours and widths animate where the existing transition machinery animates comparable fields.

- [ ] Tests first:
  - Each property parses, with its bounds clamped.
  - Bad values are reported the way the parser reports other bad values.
  - The patch fields override the theme.
  - Equality and hash, wherever Style has them.
- [ ] Implement only the plumbing; nothing draws these fields yet.
- [ ] Commit `feat(theme): text weight, italic, spacing, outline and shadow properties`.

### Task 2: FontKey and face selection

**Files:** include/widgetbox/font.hpp, include/widgetbox/text.hpp, src/text/ (font_system.cpp, face.hpp, glyph_cache.cpp), tests/text/.

**Produces:**
- `struct FontKey { std::string_view family; int weight = 400; bool italic = false; };`
- FontProvider overloads `metrics(const FontKey&, float size, float scale)`, `measure(std::string_view, const FontKey&, float, float, const TextOptions&)`, `shape(...)` and `caretStops(...)`, defaulting to the family-only calls.
- FontSystem overrides them:
  - Faces' weight and italic come from OS/2, falling back to 400 and upright.
  - Selection follows CSS font matching: nearest weight, italic preferred, then oblique synthesis.
  - Synthesised bold uses FT_Outline_Embolden, with a strength proportional to the size (about size/24 at weight 700, scaled for other weights).
  - Synthesised italic is a 12° shear matrix.
  - Glyph cache keys include the resolved face and the synthesis flags.
- Every library call site that shapes text with a Style passes a FontKey built from it. Add one helper that builds a FontKey from a Style.

- [ ] Tests first:
  - Using the test fonts in the repo, or a bundled font family with bold and italic faces if there is one; otherwise test synthesis.
  - A bold request on a regular-only family measures wider than regular.
  - An italic request differs.
  - A family holding a 700 face is chosen for weight 600.
  - A minimal provider that overrides only the old virtuals compiles and is called (Review Focus 2).
  - Cache keys: switching weight re-shapes (Review Focus 1).
- [ ] Commit `feat(text): FontKey with weight and italic, face selection and synthesis`.

### Task 3: Spacing, line height and Label maxLines

**Produces:**
- TextOptions fields appended at the end: `float letterSpacing = 0; float lineHeight = 0; int maxLines = 0;`.
- FontSystem honours them. letterSpacing is added after each cluster, not after the last on a line, and caret stops include it. lineHeight multiplies the line pitch. maxLines stops after N lines, with the ellipsis rules of elide.
- The base FontProvider default handles maxLines generically, built from shape output, so custom providers get it.
- `Label& Label::setMaxLines(int)` (negative counts as 0), `int maxLines() const`.
- Label and every Style-driven text widget pass letterSpacing and lineHeight from Style.

- [ ] Tests first:
  - Spacing widens a run by (clusters − 1) × spacing.
  - Line height doubles a two-line box's height minus one line.
  - maxLines 2 on a five-line text gives 2 lines, elided, with the ellipsis at the end.
  - Review Focus 4: one long word, an empty string.
  - maxLines 1 without wrap.
  - TextField and TextEdit caret positions stay correct with letter spacing.
- [ ] Commit `feat(text): letter spacing, line height and Label maxLines`.

### Task 4: Outline and shadow rendering

**Produces:** Style's textOutline and textShadow are drawn by every widget that draws its text through the shared text paint path. Find that path (widget_text.cpp or the Painter's glyph drawing) and add the decorations there once.

- [ ] Tests first, with the fake renderer recording draw calls, or golden images where the project uses them for text:
  - Order: shadow, then outline, then fill.
  - The shadow is offset by the given amount.
  - The outline uses glyphs from the stroked variant.
  - blur > 0 uses the blurred variant.
  - Both decorations combined.
  - None set: draws exactly as before (compare the call list).
  - An empty string draws nothing.
  - The measured size is unchanged by decorations.
  - Changing the outline width re-shapes (Review Focus 1).
- [ ] Implement:
  - The FreeType stroker builds the outline glyph variants (FT_Glyph_Stroke at width × scale, round joins).
  - A separable box or Gaussian blur on the glyph bitmap, with padding, builds the blurred variants.
  - Both are cached in the atlas, keyed by (glyph, face, size, scale, variant, parameter), and covered by the existing eviction and atlasGeneration rules.
- [ ] Commit `feat(text): outline and shadow text decorations`.

### Task 5: Rich text

**Files:** a new include/widgetbox/rich_text.hpp with src/core/rich_text.cpp; font.hpp (TextRun and shapeRuns); src/text/font_system.cpp; widgets.hpp and widgets.cpp (Label); tests.

**Produces:**
- `TextSpan`, `InlinePrompt`, `InlineImage` and `RichText`, as in the spec.
- `static RichText RichText::parse(std::string_view markup)`.
- `std::string RichText::plainText() const`.
- `struct TextRun { std::string_view utf8; FontKey font; float size; std::optional<Color> color; bool underline = false; Size inlineBox{}; }`, where an inline box with empty utf8 is an inline item.
- `virtual GlyphRun FontProvider::shapeRuns(std::span<const TextRun>, float scale, const TextOptions&)`. The base default works from today's calls; FontSystem overrides it.
- GlyphRun gains per-glyph colour (an empty vector means the paint colour) and the underline rects needed to draw. Keep it additive.
- `Label& Label::setRichText(RichText)`, `const RichText* Label::richText() const` (null when plain). setText clears it, and text() returns plainText().
- InlinePrompt draws the ButtonPrompt glyph for the current input family and re-lays out when the family changes. Reuse ButtonPrompt's glyph lookup.

- [ ] Tests first:
  - Parse cases, including Review Focus 3.
  - Spans inherit the Label style.
  - A coloured word draws in its colour.
  - Bold spans measure wider.
  - Wrapping across spans breaks at spaces.
  - Alignment centres each line.
  - maxLines with spans (Review Focus 4).
  - An inline prompt sits on the baseline and changes glyph on a family switch.
  - An inline image takes its size.
  - The accessible name is the plain text.
  - A provider without shapeRuns still renders rich text through the default.
- [ ] Commit `feat(text): rich text spans and inline items in Label`.

### Task 6: Counter decimals and time

**Produces:**
- `Counter& setNumber(double)`, `setNumberImmediate(double)`, `double number() const`.
- `setDecimals(int)`, `setGroupSeparator(std::string)`, `setDecimalSeparator(std::string)`.
- `enum class CounterTime { None, MinSec, MinSecMillis, HourMinSec }` and `setTimeFormat(CounterTime)`.
- setValue(int64) becomes setNumber(double(v)). The existing integer behaviour and tests stay unchanged, including setGrouping.

- [ ] Tests first:
  - 1234.5 with 2 decimals gives "1,234.50".
  - Separators "." and "," give "1.234,50".
  - MinSec 75.4 gives "1:15"; MinSecMillis 75.4 gives "1:15.400"; HourMinSec 3725 gives "1:02:05".
  - Negative values get a leading minus.
  - Large values (1e12) format without NaN or overflow.
  - The animation between numbers keeps the decimals.
  - Reserve digits keep the width steady across formats.
  - NaN in setNumber is ignored.
- [ ] Commit `feat(hud): Counter decimals, separators and time formats`.

### Task 7: Theme changes

**Produces:**
- `Signal<> Context::themeChanged`, and a protected `virtual void Widget::themeChanged() {}`.
- Both are triggered by setTheme, a ThemeFile reload, or a change of the provider's fontsGeneration (checked once per update).
- Per update: the widgets' virtuals are called first (parents before children, in every window, inside a dispatch guard), then the signal, at most once.

- [ ] Tests first:
  - setTheme fires both once.
  - Two setTheme calls in one update fire once.
  - Adding a font fires.
  - A handler calling setTheme fires again in the next update, not recursively (Review Focus 5).
  - A widget removed by an earlier widget's handler isn't called.
- [ ] Commit `feat(core): theme change notification`.

### Task 8: Examples and docs

- [ ] game_ui:
  - HUD text gets an outline or shadow style in its theme, replacing any effect used for readability.
  - One-sentence prompts built from Label + ButtonPrompt rows become rich text where that is simpler.
  - Any per-frame timer Label becomes a Counter with a time format.
- [ ] media_player, inventory and dashboard: code that re-measures text on theme reloads moves to themeChanged. Delete what that replaces.
- [ ] Follow the examples-no-workarounds rule throughout; the examples' tests stay unchanged in behaviour.
- [ ] README text section and the theming and text guides, for every new property and API.
- [ ] Full build, full ctest, g++-15 and clang -Werror on the changed files, docs check.
- [ ] Commit `refactor(examples): batch 3 text styling; docs`.
