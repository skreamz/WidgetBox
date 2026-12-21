# Gap batch 3: text styling — design

Gaps 10, 13, 16, 19, 20 and 44 of `docs/superpowers/notes/2026-12-20-v1-gap-audit.md`. Additive
API: text that sets none of the new properties looks and measures exactly as today.

## Why

Game HUDs need readable text over busy scenes (an outline or a shadow), and apps need weights,
italics, line height and letter spacing without loading a family per variant. Prompts such as
"Press [A] to boost" need mixed styles and an inline button glyph in one label. Timers need
decimals and mm:ss.fff instead of a Label rewritten every frame. Widgets that size from fonts
need to know when the theme or the fonts change.

## Goals, non-goals, anti-goals

- Goals: the six gaps, through Style (so themes, skins and setStylePatch all reach them) and a
  few widget setters; examples moved onto them.
- Non-goals: clickable links in rich text (Label is not focusable, and a link needs focus and a
  screen-reader action; an app can use Buttons), variable fonts' axes beyond weight, text on a
  path, gradient-filled text, full bidi (gap 34, batch 11).
- Anti-goals: a breaking change to the FontProvider seam (custom providers must keep
  compiling), and decorations that change layout sizes of existing text.

## Approaches considered

1. **Style properties plus a richer FontProvider seam with defaulted new virtuals** (chosen).
   Weight, italic, spacing and decorations live in Style and TextOptions; FontProvider gains
   overloads taking a `FontKey` and runs, whose base versions fall back to today's calls, and
   FontSystem overrides them properly.
2. A separate `TextStyle` object passed around beside Style. Cleaner seam, but a second styling
   path that themes and setStylePatch would not reach.
3. Effects only (outline and shadow as layer effects, as today). That is the gap being closed:
   it re-renders on every text change and can't combine the two.

## Design

### 1. Weight, italic, line height, letter spacing (gap 19)

- **Style:** `int fontWeight = 400` (100 to 900), `bool fontItalic = false`, `float lineHeight =
  0` (a multiplier of the font's line height; 0 means the font's own) and `float letterSpacing =
  0` (layout units added after each cluster).
- **Theme properties:** `font-weight` (a number or normal/bold), `font-style` (normal/italic),
  `line-height`, `letter-spacing`. StylePatch gains the same fields.
- **Font selection:** `FontSystem::addFont` reads each face's weight and italic from the font
  itself (OS/2 table). A family may hold several faces, and selection picks the nearest weight
  with the requested italic (the CSS matching rule).
- **Missing variants:** they are synthesised. Bold uses FreeType emboldening, italic a 12° shear.
- **The seam:**
  - `struct FontKey { std::string_view family; int weight = 400; bool italic = false; }`.
  - FontProvider gains overloads of metrics, measure, shape and caretStops taking a `const
    FontKey&`. Their default bodies call today's family-only versions, so custom providers
    compile and simply ignore weight and italic.
  - TextOptions gains `float letterSpacing = 0`, `float lineHeight = 0` and `int maxLines = 0`
    (see 3), appended at the end.

### 2. Outline and shadow (gap 16)

- **Style:** `std::optional<TextOutline> textOutline` (`float width; Color color;`) and
  `std::optional<TextShadow> textShadow` (`Vec2 offset; float blur = 0; Color color;`). Both can
  be combined. They apply to every widget that draws text through Style.
- **Theme properties:** `text-outline: <width> <color>` and `text-shadow: <x> <y> [blur]
  <color>`.
- **Rendering:**
  - Outlines are real stroked glyphs (FreeType stroker) at the physical size, cached in the
    atlas keyed by width.
  - The shadow is the glyph (or the outline, when there is one) drawn at the offset, with a
    per-glyph blurred bitmap for blur > 0, also cached.
  - Draw order: shadow, then outline, then fill.
  - Nothing is re-rendered when the text changes beyond the new glyphs' cache entries.
- **Layout:** decorations don't change a widget's measured size (as in CSS). They may overflow
  its bounds and are clipped only by an ancestor's clip. A widget that wants room adds padding.

### 3. Label maxLines (gap 10)

- `Label::setMaxLines(int)` (0 = unlimited, the default).
- With wrap on, the text stops after that many lines, and the last line ends in an ellipsis
  when text was cut. Without wrap, 1 behaves as elide does today.
- `TextOptions::maxLines` carries it to the provider. The base FontProvider implementation
  handles it, so custom providers get it for free.

### 4. Rich text (gap 20)

- **Spans:** `struct TextSpan { std::string text; std::optional<Color> color;
  std::optional<int> weight; std::optional<bool> italic; std::optional<float> size;
  std::optional<std::string> family; bool underline = false; }`.
- **Inline items:** `struct InlinePrompt { std::variant<GamepadButton, Shortcut> input; }`
  draws a ButtonPrompt glyph that follows the input family, and `struct InlineImage {
  std::string texture; Size size; }`.
- **The document:** `RichText` is a vector of `std::variant<TextSpan, InlinePrompt, InlineImage>`.
- **Markup:** `RichText::parse(std::string_view)`, a small BBCode grammar:
  - `[b]`, `[i]`, `[u]`, `[color=#rrggbb[aa]]`, `[size=N]`, `[font=name]`, each closed by its
    `[/tag]`;
  - `[prompt=A]` or `[prompt=Ctrl+S]`, and `[img=name w h]`;
  - `[[` is a literal `[`;
  - malformed tags are shown as text, never dropped silently.
- **On Label:**
  - `Label::setRichText(RichText)`. setText clears it.
  - The plain text() becomes the spans' text, which is what screen readers read; a prompt reads
    as its accessible name.
  - Wrapping, alignment (per line), maxLines and decorations all work across spans.
  - Spans inherit everything they don't set from the Label's style.
- **The seam:**
  - FontProvider gains `GlyphRun shapeRuns(std::span<const TextRun>, const TextOptions&)`,
    where a `TextRun` carries its utf8, FontKey, size and colour.
  - Its default body lays out runs from today's calls (correct, slower), and FontSystem
    overrides it with real cross-run shaping and line breaking.
  - Inline items take their measured box in the line, sitting on the baseline.

### 5. Counter decimals and time (gap 13)

- **Values with a fractional part:** `Counter& setNumber(double)`, `setNumberImmediate(double)`
  and `double number() const`. The integer setValue API stays. It is one value, and setValue(n)
  equals setNumber(n). A `setValue(double)` overload is not used, because it would make
  `setValue(5)` ambiguous.
- **Format:**
  - `setDecimals(int)` (0 to 6), `setGroupSeparator(std::string)` (default "," so today is
    unchanged; empty disables grouping, like setGrouping(false)) and
    `setDecimalSeparator(std::string)` (default ".").
  - `setTimeFormat(CounterTime)` with `enum class CounterTime { None, MinSec, MinSecMillis,
    HourMinSec }` reads the value as seconds: m:ss, m:ss.fff, h:mm:ss. Negative values get a
    leading minus.
- **Width:** setReserveDigits keeps the width steady for every format.

### 6. Theme and font changes (gap 44)

- `Signal<> Context::themeChanged`, emitted after setTheme, a ThemeFile reload, or a change of
  the font provider's fontsGeneration (new fonts), once per update at most.
- A protected virtual `void Widget::themeChanged()` is called on every widget in every window
  first, parents before children, so custom widgets can drop font-dependent caches.

### Examples (rule: each batch moves the examples onto its API)

- game_ui HUD text: outline or shadow as a style, replacing any layer effect used for
  readability.
- game_ui prompts: anything built from a Row of Label + ButtonPrompt for one sentence becomes
  rich text.
- Any per-frame Label timer becomes a Counter with a time format.
- media_player, inventory and dashboard code that measures text by hand and re-runs on theme
  reloads uses themeChanged.
- Everywhere else, the new text properties go only where they remove a workaround.

## Left to the builder

- Atlas keying and eviction for the outline and blur variants.
- The synthesised bold strength (it should scale with size).
- The exact OS/2 reading, with a fallback for fonts without that table: regular, upright.
- How Label caches rich layouts.
- Tests for each item, including: NaN and negative values (clamped or ignored, never NaN
  geometry); decorations on an empty string; a span-only Label (no plain text); markup edge
  cases (unclosed tags, nested colours, a bad colour); maxLines with a single word longer than a
  line; Counter at large values and negatives with each format; and themeChanged re-entrancy
  (a handler that calls setTheme).
