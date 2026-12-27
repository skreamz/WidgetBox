# Gap batch 11, languages: design

Date: 2026-12-27. Status: waiting for the user's approval. Part of the v1.0 gap programme
(docs/superpowers/notes/2026-12-20-v1-gap-audit.md): gap 17 (built-in text can't be translated) and
gap 34 (right-to-left text and layout, CJK line breaking, colour emoji).

## Intent

An app in French should not show "Select All" or "No such file". An app in Arabic should read from
the right, with its cursor, selection and whole layout the right way round. Japanese lines should not
start with a full stop, and an emoji should show in colour.

## Size: three batches

Reading the code showed far more than the audit estimated: about 150 built-in strings, not 29, about
35 places that assume left to right, and a text cursor model that assumes later text is further
right. So this splits, each part useful alone, each with its own plan, reviews and merge:

- **Batch 11: translated text and regional formats** (gap 17). Designed in full below.
- **Batch 11b: text** (gap 34, first half): right-to-left text, line breaking, colour emoji.
- **Batch 11c: mirrored layout** (gap 34, second half).

11b and 11c get their own design for approval. Their direction is at the end. Batch 12 follows them.

# Batch 11

## Approaches

- **One table of strings per Context, with typed ids (chosen).** Every built-in text has an id, a
  stable key and an English default. A mistyped id does not compile, and two contexts can differ.
- **A callback, `translate(english)`,** as gettext does. Small, but one English word can need two
  translations ("Open" as a title or a button), and rewording the English breaks every translation.
- **Setters on each widget.** No new idea, but about 150 of them, and an app must find every one.

## Decisions

### 1. The strings

- New header `widgetbox/strings.hpp`: `enum class StringId`, and a value class `Strings` that starts
  as English. `set(id, text)`, `get(id)`, and `key(id)` such as `edit.select_all`.
- `Context::setStrings(Strings)`, `Context::strings()`, and a `stringsChanged` signal.
- **Changing it while the app runs works.** Open menus, dialogs and find bars change too. This follows
  theme changes: a virtual `Widget::stringsChanged()` before the next layout, then the signal.
- **Text the app set itself is never replaced,** even when it equals the English default.
- **Placeholders are named:** `"{name}" already exists.` A translator can move or repeat them. An
  unknown name is an error when the text is set, not when it is shown.
- **Counts have plural forms** ("1 result", "5 results"): `zero`, `one`, `two`, `few`, `many`,
  `other`, as Unicode's CLDR names them. The library has the CLDR rules for whole numbers, picked by
  a language code; an app can give its own rule.
- **Files:** `parseStrings(text)` reads `edit.select_all = "Tout sélectionner"` lines and reports
  mistakes by line, as theme files do. `Strings::missing()` lists what is still English. A template
  with every key, its English and a note for the translator is generated and shipped with the docs.
- **The library ships English only.** Translations we can't check would be worse than none.

### 2. What is covered

- Everything a user reads or hears: menus, edit bar, find bar, file dialog, property grid, docking,
  colour picker, dialog defaults and messages, tooltips, undo names, code editor cards, accessible
  names, spoken values, and action names on Android, iOS, macOS, Windows and Linux.
- **Not translated:** names that files or code read back. Shortcut spellings, gamepad button names,
  theme and dock files, AT-SPI's own role and action names (its localised variants are translated),
  and errors for developers.
- **Key names are display only:** a new `Shortcut::text(apple, strings)` gives "Strg+S". The existing
  `text(apple)` stays English and still parses back. Menus, tooltips and prompts use the new one.
- **Code without a Context** (search patterns, item models, file systems) gains an error code beside
  its English message. The widget that shows it translates the code; an app's own message is shown as
  it is.
- Undo names keep the language they were made in.

### 3. Regional formats

A translated app that still shows "1.5" and starts weeks on the wrong day is half done.

- `Context::setRegion(Region)`: decimal and group separators, first weekday, default date format.
  A widget's own setter still wins. Defaults are today's.
- Number fields, dialogs, file sizes, the calendar and date fields follow it. Number fields still
  accept both "." and "," when typing, as today. No group separator is added to number fields.
- Month and weekday names keep their process-wide `setDateNames`, since dates are formatted without a
  Context. `setStrings` and `setRegion` refresh the date widgets, so call it first.
- `DateNames` gains month names for use inside a date, which many Slavic languages need. The
  calendar's title and spoken day become strings with placeholders, so their order can change.
- `wb::sdl3::preferredLanguages()` gives the user's languages, best first. The app chooses; the
  library never switches by itself.

### 4. Examples and docs

- editor_shell gets a Language menu, English and French, from a strings file. It changes live.
- A new guide, "Languages", tied to a test like the testing guide.

## Non-goals

- Translating the app's own text: apps have their own system, though `stringsChanged` helps them.
- A full locale library: currencies, time zones, other calendars, sorting.

## Compatibility

Additive: with nothing set, every built-in text and format is as today. For the release notes: a
subclass with its own `stringsChanged` hides or overrides the new one, and code that lists every
field of a struct that gains one is unaffected, because new fields go last.

## Testing

Written first, including:
- every id has a unique key, English text and valid placeholders;
- **a marked language:** every string replaced by a marked copy, then every widget, dialog and menu is
  opened, and any built-in text without the mark, shown or spoken, fails the test;
- a scan of the sources, so later hard-coded text fails too, with a list of allowed names;
- switching while each of them is open, with the app's own text kept;
- plural rules against CLDR's own sample numbers;
- broken and hostile strings files; each platform bridge's mapping;
- reading an unchanged string allocates nothing.

By hand on hardware: action names in TalkBack and VoiceOver in another language.

## Risk

Medium-low. The work is wide, not deep. The likeliest bug is a string that misses a live change, and
the marked-language test is there to catch it.

## Left to the builder

Exact ids and keys, the file grammar's details, how action names reach each bridge, names of the
error codes, and the wording of diagnostics.

# Direction for 11b and 11c

These steer the order of work. Each gets its own design, and approving this one does not approve them.

## 11b, text

- Right-to-left by the Unicode rules (UAX #9) and line breaks by UAX #14, one set for labels, rich
  text and the editor. Written here with tables generated from Unicode's data and checked against
  Unicode's own test files, so there is no new dependency.
- The cursor model gains a direction, and a selection can be several boxes. Left and Right move the
  way the arrow points. TextEdit is the hard part: it lays long lines out in pieces, and each piece
  must know its paragraph's direction.
- Thai and similar scripts need a dictionary to break lines. The library would take word breaks from
  the app and otherwise break between characters, never inside one.
- Colour emoji from fonts the app or the system supplies. The renderer seems to need no shader
  change; that is from reading the code, and 11b's design will test it first.

## 11c, mirrored layout

- A layout direction per Context and per subtree; menus and popups follow the widget they belong to.
- Start and End follow the direction; Left and Right stay physical.
- Containers share one helper, and widgets that draw their own parts are changed one by one. Flipping
  everything centrally would break those.
- Not mirrored: code editor, digits, compass, minimap, crosshair, touch controls, and app-drawn
  widgets unless they ask.
- The meaning of Start and End must be settled before 1.0, which is why this comes before it.
