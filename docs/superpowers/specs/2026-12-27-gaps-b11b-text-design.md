# Gap batch 11b, text: design

Date: 2026-12-27. Status: approved by the user 2026-12-27. Follows batch 11 (languages, done) and
comes before 11c (mirrored layout). It covers the first half of gap 34: right-to-left text, line
breaking and colour emoji.

## Intent

A Hebrew or Arabic sentence with a number, a bracket or an English name in it should read in the
right order, and the cursor should go where the arrow key points. A Chinese line should not start
with a full stop. An emoji should be in colour, not an empty box.

Today a purely right-to-left line works, but "שלום 12" shows the 12 backwards, labels break only at
spaces, and emoji are blank boxes unless the app has a one-colour font for them.

## What I tested first

- **Colour emoji work with what we already ship.** A test program drew emoji from all three common
  kinds of colour font (Google's bitmap font, Apple's format, and the newer vector format), with skin
  tones, flags and joined families, in 0.02 to 0.7 ms each, once per size.
- **No shader change.** The renderers already draw colour textures through the same path as glyphs.
- **The tables are small:** about 18 KB for direction and line breaking, before the smaller ones.
- Not tried yet: the right-to-left rules inside `TextEdit`'s long lines. That is the riskiest task,
  and it gets its own test against a simple, slow reference.

## Approaches

**Direction and line breaks**
- **Written here, with tables made from Unicode's data (chosen).** Unicode publishes test files for
  both (about 880,000 cases in all), so "correct" can be proven. One set of rules for everything.
- **A library** (ICU, or FriBidi with libunibreak). ICU is tens of megabytes; the small ones add two
  dependencies to every platform and still leave the cursor, selection and long-line work to us.
- **The operating system's text engine.** Each differs, and Linux has none.

**Colour glyphs**
- **HarfBuzz's own colour drawing plus our image decoder (chosen).** HarfBuzz is already a
  dependency and draws the vector kind; the bitmap kinds hold PNGs, which we can already decode.
- **FreeType with libpng.** A new dependency, and it does not draw the newer vector kind by itself.

## Decisions

### 1. Direction

- Text is ordered by Unicode's rules (UAX #9), in labels, buttons, rich text, fields and the editor.
- **Each paragraph finds its own direction** from its first letter with one. With none it is left to
  right, until 11c gives apps a direction of their own.
- `TextDirection` (`Auto`, `LeftToRight`, `RightToLeft`) can be set per text widget and in
  `TextOptions`, for a file path or a code that must read left to right.
- An ellipsis goes at the end of the text, so at the left of a right-to-left line.
- **Alignment stays as it is.** `Start` is still the left. Making it follow the direction is 11c.

### 2. Cursor and selection

- **Left and Right move the way the arrow points**, also with Shift. Backspace, Delete, Home, End
  and undo stay in the order of the text. The word keys go to the next word on that side.
- Where two directions meet, one place in the text has two places on screen. The cursor remembers
  which one it came to, as it already does at a wrapped row's end.
- A selection across directions is several boxes. So are underlines, decorations and search hits.
- `CaretStop` gains two fields at its end: the direction, and where the text before the stop ends.
  A provider that does not fill them behaves as today.

### 3. Line breaking and characters

- UAX #14 for everything that wraps. Labels then also break after a hyphen, a dash and a slash, and
  between Chinese, Japanese and Korean characters, never before a full stop or closing bracket.
- **Thai, Lao, Khmer and Burmese** need a dictionary. `Context::setWordBreaker` lets an app supply
  one. Without it they break between characters, never inside one.
- Cursor stops follow the full character rules (UAX #29), so Indian scripts work too.
- A word too long for its line still breaks anywhere, as today.

### 4. Colour emoji

- `FontSystem` draws colour glyphs from any font in the chain. `GlyphRun` marks them, so the text
  colour does not tint them; its transparency still applies.
- A character that is an emoji by default, or asks to be, prefers a colour font; one that asks to be
  plain prefers a plain one. Digits never come from the emoji font on their own.
- Bold and italic do not change an emoji. Shadows and outlines follow its shape.
- **The library ships no emoji font** (they are 1 to 10 MB). A new `wb::text::addSystemEmoji(fonts)`
  adds the system's own, and says whether it found one. Where the system does not let apps read it,
  which may include iPhones, the app brings a font.

### 5. The code editor

- A code line always starts at the left, and invisible direction marks are **shown and not obeyed**.
  They have been used to make code read differently from what it does ("Trojan Source").

### 6. Examples and docs

- The dashboard gets a small panel with Hebrew, Arabic, Japanese and emoji in one text field,
  and editor_shell uses the system's emoji.
- The Languages guide gains a chapter on scripts and fonts: Inter has no Arabic or Chinese letters,
  so an app must add fonts for its languages.

## Non-goals

- Mirroring the layout and `Start`/`End` (11c). Vertical text. Bundled fonts beyond Inter.
- A Thai dictionary. Hyphenation. Finding a system font for every script.
- Animated emoji, and emoji fonts that hold SVG pictures.

## Compatibility

Text in left-to-right scripts keeps its glyphs and positions. These changes go in the release notes:
- **some labels wrap at new places** (after a hyphen, dash or slash), and can become narrower;
- mixed right-to-left lines change order, and Left and Right change meaning in them;
- characters that showed as an empty box can show in colour once an emoji font is added;
- a build that uses the system's HarfBuzz draws vector emoji only if that copy has the drawing part.

`shapeLine`, which returned runs in text order, returns them as shown.

## Testing

Written first, including:
- all of Unicode's own test files for direction, line breaks and characters;
- random mixed text in `TextEdit`, cut into pieces and edited, against one plain layout of the line;
- every stop reachable by Left and by Right, a click on every glyph landing beside it, and selection
  boxes that cover exactly the selected glyphs;
- emoji pixels in both renderers, in linear and HDR targets, dimmed and with a shadow;
- text with no right-to-left letters: identical glyphs, and no slower beyond a set limit.

Emoji tests use tiny test fonts whose licence allows it, not the user's system fonts.

## Order of work

1. Tables and the three rule sets, against Unicode's files.
2. Direction in the font system, then rich text and the default provider.
3. Line breaking everywhere, and the word breaker.
4. Text field, then the editor, then the code editor.
5. Colour emoji, then the system emoji font.
6. Examples, guide, release notes.
