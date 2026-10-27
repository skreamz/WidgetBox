# WidgetBox Layer 2e-2: TextEdit's Extension Hooks (styled ranges, decorations, gutters, folding, anchored pop-ups, input plug-ins) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The public extension hooks "any code editor needs" (design §2 goal 4) on 2e-1's `TextEdit`: styled ranges (colour, weight and background per span, themed by class), decorations (underlines, squiggles, range highlights, boxes, with tooltips), gutters (line numbers, host marker columns), folding regions, inline and cursor-anchored pop-ups (through `Popup::openNear`), hover and a context menu, and input plug-ins (keys, typed text and presses, with an edit API) — enough that `widgetbox::code` (2f) is built from them alone, which a contract test proves before 2f starts. Also the property grid's multi-line string editor and a counted typing budget with every hook loaded on a 10k-line file.

**Architecture:**
- **Push, not pull.** Hosts push data into the TextEdit (spans per line, decorations per layer, markers per gutter, fold regions); the TextEdit stores it, maps it through every document change in `TextDocument::adjusting` (2e-1), and paints it. No host code runs in `measure`, `arrange`, `placeContent` or `paint`; host code runs only from handlers, `afterLayout()` and the plug-in hooks, which are called from input handlers.
- **Themed by class.** A span or decoration names a class; its look is the theme's rule for the virtual types `TextSpan.<class>` and `TextDecoration.<class>` (and `GutterMarker.<class>`), so theme files restyle syntax colours and diagnostics with the rest of the UI; a host may override a span class in code.
- **One place for geometry.** Everything positional goes through 2e-1's segments and `RowMap` (folded lines have 0 rows); pop-ups are placed with `rectAt` and re-placed after scrolls and edits.

**Tech Stack:** C++26 mode (common subset), CMake 4.4, Ninja, doctest 2.4.12, SDL 3.4.18. Compilers: GCC 16.2, Clang 23, NDK r30.

**Spec:** `docs/superpowers/specs/2026-10-24-layer2-editor-kit-design.md` (§2 goal 4 "Its public extension hooks are what any code editor needs: styled ranges: colour, weight and background per span; decorations: underlines, squiggles and range highlights; gutters: line numbers and margin icons or markers; folding regions; inline and cursor-anchored pop-ups: completion lists, hover cards, signature hints; input hooks: auto-indent and bracket pairing as plug-ins", and "If `widgetbox::code` can't be built from the public hooks alone, the hooks are incomplete"; §4 "Typing in TextEdit (with the code module's highlighting on) lags on a 10k-line file, or completion stalls the UI thread"; §6 "2e", "2f" (the needs mapped below), "Highlighting" (incremental re-lex from the changed line until the lexer state matches), "'Formatting'"; §8), under `docs/superpowers/specs/2026-10-21-widgetbox-design.md` (§6.4, §6.7). Scope inputs: the notes' "From Layer 2d-1" (`Popup::openNear` for caret pop-ups) and "From Layer 2d-2" (a multi-line string editor through `setEditor`); the shared Disposition table is in 2e-1's plan. **Depends on** `2026-10-26-layer2e-text-edit.md` (2e-1), merged into main; its Decisions and Global Constraints apply here unchanged.

## Global Constraints

- Everything in 2e-1's Global Constraints, verbatim: the C++26 subset and the iOS 15 bans (no `std::filesystem`, `std::format`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `expected`), no C++23 library feature missing from the NDK's or Apple's libc++ (heterogeneous `erase`/`find` included), MIT and no new dependency, no OS calls in core (only `src/sdl3/` touches SDL), ASCII public headers (`\u` escapes in `.cpp`), `-Werror`, single-threaded UI with safe removal from any handler, doctest with no `;` in test names, layout units, counted (not timed) performance tests, no enumerator named `None` (this plan: `DecorationKind::Highlight` .. `Strike`), the three-place theme rules (`src/core/themes_builtin.cpp`, `examples/theme_switcher/themes/widgets.wbtheme`, `kBuiltinTriples` in `tests/core/test_theme_file_examples.cpp`, in the same task), the layout rule (`measureCached`/`arrangeCached`; `measure`, `arrange`, `measureContent` and `placeContent` run no user code), signals only from handlers or `afterLayout()` (public setters emit nothing), fluent `onX` helpers re-declared on subclasses, `widgetbox::core` as the target, text only through `FontProvider`/`TextCache` (MonoTestFont in `tests/core`, FontSystem in `tests/text`), the builds and filters (confirm each `cmake --build` exited 0 before trusting ctest; `-sf="..."`; sanitizer output grepped for `runtime error`; SDL `-R sdl3`, offscreen).
- **Android:** only through `cmake -DJOB=android -P tools/ci/run.cmake` or `tools/mobile/android_smoke.sh` (port 5580). Never a bare `adb`; never emulator-5554, emulator-5556 or device 3B15AB00E3K00000. Never push.
- **Host code is user code.** Plug-in hooks, `contextMenu().aboutToOpen` handlers and the handlers of every new signal may throw, edit the document, change selections, or remove the plug-in, the TextEdit or its window; every call site is inside a dispatch scope and checks the TextEdit is still alive afterwards (the 2b-1 `Watch` pattern). An exception propagates from the handler after the TextEdit's state is consistent.

## Review Focus

1. **Plug-ins and handlers that misbehave** (a `keyDown` that throws, a `textInput` that removes its own plug-in, a hook that destroys the TextEdit, a hook that calls `applyEdits` with overlapping ranges, a `textInput` that calls `typeText` (recursion), an `edited` hook that edits). Nothing dangles, the event ends once, recursion stops with `std::logic_error` instead of looping, and the TextEdit stays usable. Tests: Task 6, "a throwing keyDown propagates and the next key works", "a plug-in removing itself from textInput is safe", "removing the TextEdit from a hook is safe", "typeText from textInput throws a logic error", "an edit from the edited hook joins the event's edit".
2. **Pushed data that is wrong** (spans past the line's end, unsorted or overlapping spans, a span class never themed, decorations with reversed or out-of-range positions, a marker on line 10 000 000, fold regions that cross or end before they start, an empty fold). Everything is clamped, sorted or dropped, never crashes, and the documented rule says which. Tests: Task 1, "spans are clamped, sorted and resolved by layer priority"; Task 2, "decorations with reversed or out-of-range ranges are normalised"; Task 3, "a marker past the last line is ignored"; Task 4, "crossing and inverted regions are dropped".
3. **Anchored data through edits** (typing at a span's or decoration's edge, deleting a whole decorated range, Enter inside a span, joining two marked lines, an edit inside a folded region, undo bringing deleted text back, another view editing the shared document). Data moves with its text; edge insertions never grow a decoration; a fold an edit touches unfolds. Tests: Task 1, "Enter inside a span splits it onto the new line"; Task 2, "typing at a decoration's edges does not grow it", "deleting a decorated range leaves an empty decoration at the cut"; Task 3, "joining two marked lines keeps the first line's marker"; Task 4, "an edit inside a folded region unfolds it", "another view's edit maps this view's folds".
4. **Pop-ups at the edges of the view** (a completion opened at the last visible row, the caret scrolled out of view while a popup is open, the window shrunk, Escape with a popup open while multi-cursor, a hover card while typing). Pop-ups flip and clamp, follow the anchored position, close when it leaves the view, and Escape closes the popup before collapsing carets. Tests: Task 5, "a popup at the last visible row flips above", "a popup follows its position through scrolling and edits", "a popup closes when its position leaves the view", "Escape closes the popup before collapsing carets", "typing ends the hover".
5. **Everything loaded at once on a large file** (10 000 lines with spans on every line, 2 000 decorations, 1 000 markers, 500 folds, a re-lexing highlighter, a completion plug-in). Typing stays bounded by the visible rows and the re-lexed lines; mapping touches only data at or after the edit. Tests: Task 8, "typing with every hook loaded costs the visible rows and one re-lexed line", "decoration mapping touches only decorations after the edit".

---

## Decisions

- **Staging and packaging.** 2e-2 has 9 tasks, all in `widgetbox::core`. New public header `text_edit_hooks.hpp` (the hook types and `TextEditPlugin`, included by `text_edit.hpp`); new sources `src/core/text_edit_spans.cpp`, `text_edit_decorations.cpp`, `text_edit_gutter.cpp`, `text_edit_folding.cpp`, `text_edit_popups.cpp`, `text_edit_plugins.cpp`.
- **Styled ranges** (design "colour, weight and background per span").
  - `struct TextSpan { std::uint32_t begin = 0, end = 0; std::uint16_t cls = 0; };` (byte columns in one line; `cls` from `spanClass`; 0 is "no class" and paints nothing). `std::uint16_t TextEdit::spanClass(std::string_view name)` interns a class name (at most 65 535 per TextEdit; past that it throws `std::length_error`); `std::string_view spanClassName(std::uint16_t) const`.
  - Layers: `using SpanLayerId = std::uint16_t;` `SpanLayerId spanLayer(std::string_view name, int priority = 0)` (creates the layer or finds it and sets its priority); `TextEdit& setLineSpans(SpanLayerId layer, std::size_t line, std::span<const TextSpan> spans)`; `TextEdit& clearSpans(SpanLayerId layer, std::size_t firstLine = 0, std::size_t lastLine = SIZE_MAX)`; `std::span<const TextSpan> lineSpans(SpanLayerId layer, std::size_t line) const`. Spans are clamped to the line, snapped outward to code-point boundaries, empty ones dropped, sorted; within a layer a later span wins where spans overlap; across layers the higher priority wins (ties: the later-created layer), field by field (a foreground from one, a background from another).
  - Look: a class resolves through the theme as `theme().resolve("TextSpan", <class>, 0)`; a field equal to the same field of the class-less `resolve("TextSpan", "", 0)` counts as unset (the TextEdit's own value applies). Used fields: `foreground`, `background`, `fontFamily` (weight by family name, as everywhere: "Inter SemiBold"). `TextEdit& setSpanStyle(std::string_view cls, std::optional<TextSpanStyle> style)` with `struct TextSpanStyle { std::optional<Color> foreground, background; std::optional<std::string> fontFamily; };` overrides the theme per class (nullopt removes the override). While the TextEdit is disabled, span foregrounds are ignored. Resolved looks are cached per theme generation.
  - Painting: glyph colours per glyph, by the glyph's cluster byte, through a new `Painter::glyphRun(const GlyphRun& run, Vec2 originLayout, std::span<const Color> glyphColors)` (one colour per glyph, `glyphColors.size() == run.dst.size()`, else it draws nothing; a colour with alpha 0 skips its glyph); span backgrounds are filled from the segment's stops behind the selection. A family change splits segments there (shaping restarts, as at chunk edges); colour changes do not.
  - Mapping (in `adjusting`): inserted lines get no spans; removed lines lose theirs; on the edited line, spans after the edit shift by the byte delta, spans overlapping a removed range shrink, a span containing an insertion grows with it, and a line break inserted inside a line moves the spans after it to the new line (the span it splits is cut in two). Hosts re-push afterwards (2f's highlighter does, from `changed`). `stats().spansMapped` counts spans moved.
  - Lazy producers: `std::pair<std::size_t, std::size_t> visibleLines() const` (half-open, as the find bar's internal `Impl::visibleLines`: the first line with a laid-out visible row and one past the last; {0, 0}, empty, before the first layout) and `Signal<std::size_t, std::size_t> visibleLinesChanged` (from `afterLayout()` when they change), so a highlighter lexes what is shown first.
- **Decorations** (design "underlines, squiggles and range highlights"). `enum class DecorationKind { Highlight, Underline, Squiggle, Box, Strike };` `struct TextDecoration { TextRange range; std::string cls; DecorationKind kind = DecorationKind::Highlight; std::string tooltip; };`. Layers: `using DecorationLayerId = std::uint16_t;` `DecorationLayerId decorationLayer(std::string_view name, int priority = 0)`; `TextEdit& setDecorations(DecorationLayerId layer, std::vector<TextDecoration> decorations)` (replaces the layer; ranges clamped and normalised, kept sorted by start); `std::span<const TextDecoration> decorations(DecorationLayerId layer) const` (as mapped); `std::vector<const TextDecoration*> decorationsAt(TextPosition p) const` (every layer, highest priority first).
  - Look: `theme().resolve("TextDecoration", <cls>, 0)`: Highlight fills `background`; Underline (1 unit, at least 1 px, at the row's bottom), Squiggle (a zigzag of period 4 and amplitude 1.5 units along the row's bottom, `strokePolyline` 1 unit wide) and Strike (1 unit at mid-height) use `foreground`; Box strokes `border` with `borderWidth` (at least 1 unit) and `radius`. An empty range draws over the cluster at its position, or 4 units wide at a line's end (LSP diagnostics are often empty). Order per row: current line, Highlight decorations (by layer priority, low first), span backgrounds, find matches, selection, glyphs, Box, Underline, Squiggle, Strike, carets.
  - Mapping: both ends move with the text; an insertion exactly at either end stays outside (a decoration never grows from its edges); a deletion of the whole range leaves an empty decoration at the cut (kept until the host replaces it). Each layer is mapped from the first decoration at or after the edit (binary search), so `stats().decorationsMapped` counts only those.
  - Tooltips: `tooltipAt` (2d-1) answers, for a point over decorated text, the non-empty tooltips of `decorationsAt` that position joined by `"\n"`, anchored at the decorated cluster's rect; otherwise the TextEdit's own tooltip applies.
- **Gutters** (design "line numbers and margin icons or markers"). The gutter is a strip at the text box's left, scrolled vertically with the text and never horizontally; its columns, left to right by `order`: host marker columns, line numbers (order 0), the folding column (order 100). `TextEdit& setLineNumbers(bool)` (default false): the line's number (1-based) on its first visual row, right-aligned in a column as wide as the digits of `lineCount()` (at least 2) measured with `"0"`, part `line-number` (`line-number-current` for lines holding a caret), plus the `gutter` part's horizontal padding. `TextEdit& addGutter(std::string id, float width, int order = -100)`, `removeGutter(std::string_view id)`, `TextEdit& setGutterMarker(std::string_view gutter, std::size_t line, std::optional<GutterMarker> marker)`, `clearGutterMarkers(std::string_view gutter)`, `const GutterMarker* gutterMarker(std::string_view gutter, std::size_t line) const`, `float gutterWidth() const`. `struct GutterMarker { std::string cls; std::optional<Icon> icon; std::string text; std::string tooltip; };` drawn centred in its row's cell: the icon (tinted with `resolve("GutterMarker", cls, 0).foreground` when monochrome), else the text, else a filled circle 0.6 of the smaller of the column width and the line height, in that foreground. A marker's tooltip answers `tooltipAt` over its cell. Markers of removed lines are dropped, except that a change's first line keeps its own; inserted lines have none; a marker past the last line is ignored. Pointer: a mouse or pen press in the gutter (or a touch tap) emits `Signal<std::string_view, std::size_t, const PointerEvent&> gutterPressed` (gutter id, `"line-numbers"` or `"folding"` for the built-in columns, the line); a press on line numbers also selects that line (Shift extends, a drag extends by lines) before the signal. The cursor over the gutter is Arrow.
- **Folding** (design "folding regions"). `struct FoldRegion { std::size_t startLine = 0, endLine = 0; };` (the start line stays shown; lines `startLine + 1` through `endLine` hide when folded). `TextEdit& setFoldRegions(std::vector<FoldRegion>)` (sorted; regions with `endLine <= startLine` or past the document, duplicates of a start line (the outermost kept) and regions crossing an earlier kept one are dropped; a region with the same start line as a folded one stays folded); `foldRegions()`, `bool fold(std::size_t startLine)`, `bool unfold(std::size_t startLine)`, `bool toggleFold(std::size_t startLine)`, `foldAll()`, `unfoldAll()`, `bool isFolded(std::size_t startLine) const`, `bool isLineHidden(std::size_t line) const`; `Signal<> foldsChanged` (from the input that folded or unfolded, or from `afterLayout()` when an edit or a selection unfolded one; never from these calls by code). A folded line's text is followed by a box showing U+2026 (part `fold`; a click on it unfolds). Hidden lines have 0 rows in the `RowMap`; Up/Down, PageUp/PageDown and row geometry skip them; a selection placed or extended into a hidden line (by code, find, undo, Primary+D, a drag) unfolds every region hiding it. Mapping: regions move with line inserts and removes; a region whose start line is removed is dropped; one whose hidden lines or start line's line break an edit touches unfolds; one left with `endLine <= startLine` is dropped. The folding column shows an arrow on each region's start line (`fold-marker` part: down when unfolded, right when folded; a press toggles) while there are regions and `setFoldMarkers(true)` (the default). Keys: Primary+Shift+`[` folds the innermost region containing the primary caret's line, Primary+Shift+`]` unfolds it. Copying a selection across a folded region copies the hidden text too. Helper: `std::vector<FoldRegion> indentFoldRegions(const TextDocument& doc, int tabWidth = 4)` (a non-blank line followed by lines indented deeper (a tab counts `tabWidth` columns; blank lines between them belong to the region, trailing blank lines do not) starts a region ending at the last deeper line; O(lines)).
- **Anchored pop-ups, hover and the context menu** (design "inline and cursor-anchored pop-ups: completion lists, hover cards, signature hints"; notes "From Layer 2d-1").
  - `std::optional<Rect> caretRect() const` (`rectAt(caret())`). `Popup* openPopupAt(Popup& popup, TextPosition at, Placement placement = Placement::Below)`: opens through `popup.openNear(*this, *rectAt(at), placement)` (its refusals and throws apply) and returns `&popup`, or returns null and opens nothing when `at` is not on a laid-out visible row. The TextEdit tracks every popup it opened this way (dropped on its `closed` or `destroyed`), maps its position through edits, and from `afterLayout()` re-places it (`openNear` again, which re-places an open popup) whenever its rect moved (a scroll, an edit, wrapping, folding, a resize), or closes it when the position is no longer on a visible row. `closePopups()` closes them all. The TextEdit never focuses these popups; a host keeps their contents unfocusable on press (as ComboBox's list) and drives them by keys through a plug-in. Escape and Back go first to the topmost dismissible popup (the window's rule), so a dismissible completion list closes before carets collapse.
  - Hover: a mouse or pen resting without buttons over the text for `kHoverSeconds` 0.5 emits `Signal<TextPosition, Rect> hoverRested` (the position under the pointer and its cluster's rect) from `afterLayout()` (the rest timer only requests it); after a `hoverRested`, `Signal<> hoverEnded` is emitted once, from the handler or layout that ends it: the pointer moves to another cluster or leaves the text box, a key or button is pressed, the view scrolls or the text changes.
  - `Signal<> viewChanged`: from `afterLayout()` after any layout in which visible positions moved (scroll, edit, wrap, fold, resize, font).
  - Context menu: `Menu& contextMenu()` (created on first use as the TextEdit's `setContextMenu`, Dropdown's lifetime pattern, removed with the TextEdit). On `aboutToOpen` the TextEdit first refills it: Undo, Redo, separator, Cut, Copy, Paste, separator, Select All, then Find... (each enabled per state; read-only hides the editing items); host handlers connected to `contextMenu().aboutToOpen` run after and may add items. A secondary press outside every selection first moves the primary caret there (one caret).
- **Input plug-ins** (design "input hooks: auto-indent and bracket pairing as plug-ins").
  - `class TextEditPlugin { public: virtual ~TextEditPlugin() = default; virtual void attached(TextEdit&) {} virtual void detached(TextEdit&) {} virtual bool keyDown(TextEdit&, const KeyEvent&) { return false; } virtual bool textInput(TextEdit&, std::string_view text) { return false; } virtual bool pointerDown(TextEdit&, const PointerEvent&, TextPosition at) { return false; } virtual void edited(TextEdit&) {} virtual void selectionChanged(TextEdit&) {} };`
  - `TextEdit& addPlugin(std::shared_ptr<TextEditPlugin> plugin, int priority = 0)` (`attached` runs; adding one twice throws `std::logic_error`), `bool removePlugin(const TextEditPlugin& plugin)` (`detached` runs), `std::vector<std::shared_ptr<TextEditPlugin>> plugins() const`. Called in descending priority, ties in add order, over a snapshot (a plug-in added or removed during a hook takes effect for the next event; a removed one is not called again in this event); the first `true` stops the walk and consumes the event.
  - Order: `keyDown` for every key-down while focused and not composing, before TextEdit's own keys (so Up/Down/Enter/Tab/Escape reach a completion plug-in first; Escape reaches the focused widget only when no dismissible popup is open); `textInput` for typed text and IME commits before they are inserted (a `true` means the plug-in inserted, transformed or dropped it); `pointerDown` for mouse and pen presses on the text (with the position under them) before caret placement; `edited` after each input event that edited (plug-ins' own edits included), then the `edited` signal; `selectionChanged` before the signal of that name. Read-only TextEdits still call `keyDown`, `pointerDown` and `selectionChanged`.
  - Edit API (public, for plug-ins and hosts): `std::vector<TextRange> applyEdits(std::vector<TextReplace> edits, std::vector<TextSelection> selectionsAfter = {}, EditMerge merge = EditMerge::Never)` (one `TextDocument::applyEdits` with this view's selections before and the given ones after (empty: the current selections mapped), refused (returns empty) when read-only); `void insertText(std::string_view text, EditMerge merge = EditMerge::Typing)` (typing's insertion at every selection, without the `textInput` hooks); `void typeText(std::string_view text)` (the whole typing path: hooks, then `insertText`; for hosts, tests and on-screen keyboards). Called inside an input event, these edits are part of that event (one `edited`) and of its undo step: every recorded edit after the event's first is recorded with `EditMerge::Join` (2e-1 final review), which joins the newest group under `setUndoSelectionsAfter`'s condition and keeps a typing run open, so a bracket pairer's `)` after a typed `(` and an `edited` hook's edit after an Enter both join the event's step while consecutive typed letters still merge into one. Events are not wrapped in `beginUndoGroup`/`endUndoGroup` (both end a typing run). The `edited` rule is 2e-1's (`text_edit.hpp`): user gestures and the public edit commands (cut, paste, undo, redo, replaceCurrent, replaceAll) emit it, `setText`, `appendText` and document edits by code do not. Of the new calls, `typeText` is the public typing command (an on-screen keyboard's gesture): called outside an input event it emits `edited` once, after its hooks, as `paste` does; `applyEdits` and `insertText` are edits by code: outside an input event they emit nothing. `typeText` from inside a `textInput` hook throws `std::logic_error` (recursion); an edit from an `edited` hook is allowed, joins the event's step and does not call `edited` again.
- **The property grid's multi-line string editor** (notes "From Layer 2d-2"). A built-in editor key `"text"` (`PropertyDesc::editor = "text"`, or `PropertyClass`'s `editor("text")`) for String rows: a `TextEdit` with `WrapMode::Viewport`, `setHeightInLines(1, 8)` (it grows with its text to 8 rows, then scrolls), `setTabMovesFocus(true)`, read-only when the row is. Mixed: empty text and the placeholder "—". It commits (`ctx.apply(text)`, edit label "Edit <label>") on blur and on Primary+Enter (an internal plug-in consumes it) when the text differs from the value it showed; Escape with changed text restores the value and is consumed, otherwise bubbles; `refresh` leaves a focused editor with changed text alone (as the `"string"` editor). Its own Primary+Z undoes inside the text while focused; the committed change is one grid edit (one `UndoStack` entry when the grid has one).
- **What 2f needs, and the hook for each** (design §6 "2f"; the contract test in Task 8 builds each from public headers only):

| 2f need | Hook |
|---|---|
| Highlighters with incremental re-lex from the changed line until the lexer state matches | `TextDocument::changed` (`before`/`after` give the first changed line and the line delta; the host keeps per-line lexer state, shifted by the delta), `spanLayer` + `setLineSpans`, `visibleLines`/`visibleLinesChanged` to lex the shown lines first and the rest in idle slices (a Context timer) |
| Built-in lexers for Lua, Python, C++, C# and their colours | span classes themed as `TextSpan.<class>` (2f adds the built-in rules for its classes) |
| Auto-indent and bracket and quote pairing plug-ins | `TextEditPlugin::keyDown` (Enter, Backspace between a pair), `textInput` (an opening character, typing over an auto-inserted closer), `applyEdits`/`insertText` with `EditMerge::Typing` (the pair is one undo step with the typing) |
| Completion lists | `textInput`/`keyDown` triggers, `openPopupAt(list, wordStart)`, `keyDown` routing Up/Down/PageUp/PageDown/Enter/Tab while open, Escape through the popup's dismissal, `applyEdits` to accept, `viewChanged` and the tracked re-placement, `closePopups` |
| Diagnostics (error and warning squiggles) | `decorationLayer` + `setDecorations` (Squiggle, classes `error`, `warning`, `info`, `hint`, tooltips), gutter markers (`addGutter`, `setGutterMarker`) |
| Hover info | `hoverRested`/`hoverEnded`, `openPopupAt` |
| Signature help | `textInput` (`(` and `,`), `openPopupAt(..., Placement::Above)` |
| Go-to-definition | `pointerDown` with Primary, `keyDown` (F12), `contextMenu().aboutToOpen`; `setSelection` + `revealPosition` (or the host opens another document) |
| LSP document sync | `TextDocument::changed` (`before` range and `inserted` text, `revision()`), `utf16Column`/`fromUtf16` |
| Whole-document formatting (the server's format request) | `applyEdits` with every returned edit (one undo step) |
| Semantic tokens from the server | a second span layer with a higher priority |
| Folding ranges from the server or by indentation | `setFoldRegions`, `indentFoldRegions` |
| Bracket-match and occurrence highlights | `selectionChanged` (plug-in or signal), `setDecorations` with Box or Highlight |
| Host-supplied sources (engine API symbols) | the same hooks; nothing TextEdit-specific |

- **Out of scope, recorded:** inline widgets and inline hints drawn between characters (inlay hints, code lens: a later decoration kind, since segments would need gaps); a minimap; per-span font sizes and italics (no italic faces are embedded; weights by family only); sticky scroll; a breakpoint UI (markers and `gutterPressed` are its parts); multiple views split inside one TextEdit (two TextEdits sharing a document do it).

---

## File Structure

```
include/widgetbox/text_edit_hooks.hpp (new) TextSpan, TextSpanStyle, SpanLayerId, DecorationKind, TextDecoration,
                                      DecorationLayerId, GutterMarker, FoldRegion, TextEditPlugin, indentFoldRegions
include/widgetbox/text_edit.hpp       the hook API on TextEdit; TextEditStats gains spansMapped, decorationsMapped
include/widgetbox/painter.hpp         Painter::glyphRun with per-glyph colours
src/core/text_edit_spans.cpp, text_edit_decorations.cpp, text_edit_gutter.cpp, text_edit_folding.cpp,
  text_edit_popups.cpp, text_edit_plugins.cpp (new)
src/core/text_edit.cpp, text_edit_layout.cpp, text_edit_detail.hpp, painter.cpp, property_editors.cpp,
  themes_builtin.cpp
include/widgetbox/property_grid.hpp   documents the "text" editor key
CMakeLists.txt
tests/core/test_text_spans.cpp, test_text_decorations.cpp, test_text_gutter.cpp, test_text_folding.cpp,
  test_text_popups.cpp, test_text_plugins.cpp, test_property_text_editor.cpp, test_text_code_contract.cpp,
  test_text_hooks_perf.cpp (new); test_painter.cpp, test_theme_file_examples.cpp
examples/editor_shell/main.cpp, examples/theme_switcher/main.cpp, examples/theme_switcher/themes/widgets.wbtheme
README.md, docs/guides/text-edit.md, docs/guides/inspector.md, docs/guides/theming.md,
  docs/superpowers/notes/2026-10-21-layer1a-followups.md
```

---

### Task 1: Styled ranges: span classes, layers, per-glyph colours and lazy producers

**Files:**
- Create: `include/widgetbox/text_edit_hooks.hpp`, `src/core/text_edit_spans.cpp`, `tests/core/test_text_spans.cpp`
- Modify: `include/widgetbox/text_edit.hpp`, `include/widgetbox/painter.hpp`, `src/core/painter.cpp`, `tests/core/test_painter.cpp`, `src/core/text_edit_layout.cpp`, `src/core/text_edit_detail.hpp`, `src/core/text_edit.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: 2e-1 (segments, `TextDocument::adjusting`, `stats()`), `Theme::resolve`, `Theme::generation`, `Painter::glyphRun`.
- Produces (painter.hpp): `void glyphRun(const GlyphRun& run, Vec2 originLayout, std::span<const Color> glyphColors);` per Decisions "Styled ranges".
- Produces (text_edit_hooks.hpp): `struct TextSpan`, `struct TextSpanStyle`, `using SpanLayerId = std::uint16_t;`.
- Produces (TextEdit): `spanClass`, `spanClassName`, `spanLayer`, `setLineSpans`, `clearSpans`, `lineSpans`, `setSpanStyle`, `visibleLines`, `Signal<std::size_t, std::size_t> visibleLinesChanged` with `onVisibleLinesChanged`; `TextEditStats::spansMapped`.

- [ ] **Step 1: Write the failing tests** (`test_text_spans.cpp`, and one in `test_painter.cpp`):
  - "glyphRun with per-glyph colours colours each glyph and skips transparent ones" (test_painter.cpp: three glyphs, colours red, transparent, blue: two quads with those vertex colours; a size mismatch draws nothing).
  - "a span colours its glyphs from the theme class" (a theme rule `TextSpan.keyword {foreground #FF0000}`; spans on `"int x"` [0, 3) keyword: the RecordingRenderer's first three glyph quads are red, the rest the TextEdit's foreground).
  - "an unthemed class paints like plain text".
  - "setSpanStyle overrides the theme and nullopt restores it".
  - "a span background fills behind the selection".
  - "a span's font family splits shaping" (`TextSpan.bold {fontFamily "Bold"}` (MonoTestFont ignores the family; the test counts `stats().segmentsShaped` per line: 3 for a middle span)).
  - "spans are clamped, sorted and resolved by layer priority" (a span past the line's end clamps; unsorted input is sorted; layer A (priority 0) foreground red over [0, 5), layer B (priority 1) foreground blue over [2, 3) and background over [0, 5): glyph 2 blue, the others red, all with B's background).
  - "spans move with typing and shrink with deletions" (insert at column 1 inside [0, 3): [0, 4); delete [1, 2): back; insert before: shifted).
  - "Enter inside a span splits it onto the new line".
  - "visibleLinesChanged reports the shown lines after scrolling" (from `afterLayout`; not from `setLineSpans`).
  - "a host changed handler connected before the view sees spans already mapped" (connect `document().changed` before creating the TextEdit; inside it, `lineSpans` of the edited line is already shifted).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `widgetbox/text_edit_hooks.hpp`.
- [ ] **Step 3: Implement** as specified (span storage per layer is a vector of per-line span vectors, shifted with line inserts and removes).
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_text_spans.cpp,*test_painter.cpp,*test_text_edit.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_text_spans.cpp"` (no `runtime error`).
- [ ] **Step 5: Commit.** `feat(core): TextEdit styled ranges: themed span classes in prioritised layers, mapped through edits`

---

### Task 2: Decorations: highlights, underlines, squiggles, boxes and strikes, with tooltips

**Files:**
- Create: `src/core/text_edit_decorations.cpp`, `tests/core/test_text_decorations.cpp`
- Modify: `include/widgetbox/text_edit_hooks.hpp`, `include/widgetbox/text_edit.hpp`, `src/core/text_edit_layout.cpp`, `src/core/text_edit.cpp`, `src/core/themes_builtin.cpp`, `examples/theme_switcher/themes/widgets.wbtheme`, `tests/core/test_theme_file_examples.cpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Task 1, `Painter::strokePolyline`, `strokeRoundedRect`, `Widget::tooltipAt`, `TooltipSpot`.
- Produces: `enum class DecorationKind`, `struct TextDecoration`, `using DecorationLayerId = std::uint16_t;`; TextEdit `decorationLayer`, `setDecorations`, `decorations`, `decorationsAt`, `std::optional<TooltipSpot> tooltipAt(Vec2) const override`; `TextEditStats::decorationsMapped`.
- Built-in rules (and widgets.wbtheme, triples `{"TextDecoration", "error", ""}`, `{"TextDecoration", "warning", ""}`, `{"TextDecoration", "info", ""}`, `{"TextDecoration", "hint", ""}`, `{"TextDecoration", "highlight", ""}`, `{"TextDecoration", "box", ""}`):
  - `TextDecoration.error {foreground danger}`; `TextDecoration.warning {foreground warning}`; `TextDecoration.info {foreground primary}`; `TextDecoration.hint {foreground textMuted}`; `TextDecoration.highlight {background highlight}`; `TextDecoration.box {border textMuted, borderWidth 1, radius radiusSm}`

- [ ] **Step 1: Write the failing tests** (`test_text_decorations.cpp`):
  - "a squiggle draws a zigzag under its range in the class colour" (an `error` Squiggle on [{0, 2}, {0, 5}): a polyline in `danger` between x 8 + 2 * 8.4 and 8 + 5 * 8.4 at the row's bottom).
  - "each kind paints in its place in the order" (Highlight before the glyphs, Underline/Strike/Box after; per the RecordingRenderer's command order).
  - "an empty range draws over its cluster" (and 4 units at a line's end).
  - "a decoration across lines draws on every row it covers, folded or wrapped rows included" (wrapped: both rows).
  - "typing at a decoration's edges does not grow it" and "typing inside grows it".
  - "deleting a decorated range leaves an empty decoration at the cut".
  - "decorations with reversed or out-of-range ranges are normalised".
  - "the tooltip over a decoration joins its layers' tooltips" (two layers: `"type error\nunused"`, anchored at the cluster; outside: the TextEdit's own tooltip).
  - "undo brings the text back but not a deleted decoration's length" (documented: the host re-pushes).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `TextEdit::decorationLayer`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_text_decorations.cpp,*test_text_spans.cpp,*test_tooltip.cpp,*test_theme_file_examples.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_text_decorations.cpp"` (no `runtime error`).
- [ ] **Step 5: Commit.** `feat(core): TextEdit decorations: highlights, underlines, squiggles, boxes and strikes with tooltips`

---

### Task 3: Gutters: line numbers and marker columns

**Files:**
- Create: `src/core/text_edit_gutter.cpp`, `tests/core/test_text_gutter.cpp`
- Modify: `include/widgetbox/text_edit_hooks.hpp`, `include/widgetbox/text_edit.hpp`, `src/core/text_edit_layout.cpp`, `src/core/text_edit.cpp`, `src/core/themes_builtin.cpp`, `examples/theme_switcher/themes/widgets.wbtheme`, `tests/core/test_theme_file_examples.cpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Tasks 1-2, `Icon` (command.hpp), `Painter::image`, `Painter::fillRoundedRect`, `TextCache::measure`.
- Produces: `struct GutterMarker`; TextEdit `setLineNumbers`, `lineNumbers`, `addGutter`, `removeGutter`, `setGutterMarker`, `clearGutterMarkers`, `gutterMarker`, `gutterWidth`, `Signal<std::string_view, std::size_t, const PointerEvent&> gutterPressed` with `onGutterPressed`; `styleParts()` appends `{"gutter", "line-number", "line-number-current", "fold-marker", "fold"}` (Task 4 uses the last two).
- Built-in rules (and widgets.wbtheme, triples `{"TextEdit", "", "gutter"}`, `{"TextEdit", "", "line-number"}`, `{"TextEdit", "", "line-number-current"}`, `{"TextEdit", "", "fold-marker"}`, `{"TextEdit", "", "fold"}`, `{"GutterMarker", "error", ""}`, `{"GutterMarker", "warning", ""}`, `{"GutterMarker", "info", ""}`, `{"GutterMarker", "breakpoint", ""}`):
  - `TextEdit::gutter {background transparent, padding {4, 0, 8, 0}}`; `TextEdit::line-number {foreground textMuted}`; `TextEdit::line-number-current {foreground text}`; `TextEdit::fold-marker {foreground textMuted}`; `TextEdit::fold {background highlight, foreground textMuted, radius radiusSm, padding {4, 0, 4, 0}}`
  - `GutterMarker.error {foreground danger}`; `GutterMarker.warning {foreground warning}`; `GutterMarker.info {foreground primary}`; `GutterMarker.breakpoint {foreground danger}`

- [ ] **Step 1: Write the failing tests** (`test_text_gutter.cpp`):
  - "line numbers widen with the line count" (99 lines: two digits, `gutterWidth() == 4 + 2 * 8.4 + 8`; 100 lines: three digits; the text box starts after it).
  - "a wrapped line shows its number on its first row only".
  - "the current line's number uses the current part" (two carets: two current numbers).
  - "the gutter scrolls vertically and never horizontally".
  - "marker columns order left of the line numbers by order" (`addGutter("bookmarks", 16)` and `addGutter("diagnostics", 12, -50)`).
  - "a marker draws its icon, text or dot in its class colour" and "a marker's tooltip answers over its cell".
  - "pressing a gutter emits gutterPressed with the line" and "pressing a line number selects the line and Shift extends".
  - "markers follow inserted lines and are dropped with removed ones" and "joining two marked lines keeps the first line's marker".
  - "a marker past the last line is ignored".
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `TextEdit::setLineNumbers`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_text_gutter.cpp,*test_text_edit.cpp,*test_text_wrap.cpp,*test_theme_file_examples.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_text_gutter.cpp"` (no `runtime error`).
- [ ] **Step 5: Commit.** `feat(core): TextEdit gutters: line numbers and host marker columns`

---

### Task 4: Folding regions

**Files:**
- Create: `src/core/text_edit_folding.cpp`, `tests/core/test_text_folding.cpp`
- Modify: `include/widgetbox/text_edit_hooks.hpp`, `include/widgetbox/text_edit.hpp`, `src/core/text_edit_layout.cpp`, `src/core/text_edit.cpp`, `src/core/text_edit_gutter.cpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Task 3 (the folding column, `fold-marker`, `fold`), 2e-1's `RowMap::setRows(line, 0)`.
- Produces: `struct FoldRegion`, `std::vector<FoldRegion> indentFoldRegions(const TextDocument& doc, int tabWidth = 4);` TextEdit `setFoldRegions`, `foldRegions`, `fold`, `unfold`, `toggleFold`, `foldAll`, `unfoldAll`, `isFolded`, `isLineHidden`, `setFoldMarkers`, `Signal<> foldsChanged` with `onFoldsChanged`, per Decisions "Folding".

- [ ] **Step 1: Write the failing tests** (`test_text_folding.cpp`):
  - "indentFoldRegions finds nested regions and skips trailing blank lines" (a Python-like text: the expected `{start, end}` list).
  - "folding hides the region's lines and shows the ellipsis box" (content height drops by the hidden rows; the box after the start line's text; clicking it unfolds).
  - "Down skips hidden lines".
  - "the fold arrow toggles and Primary+Shift+brackets fold and unfold at the caret" (`foldsChanged` once each).
  - "a selection placed inside a folded region unfolds it" (by `setSelection`, `findNext`, undo).
  - "an edit inside a folded region unfolds it" and "an edit above a fold shifts it".
  - "crossing and inverted regions are dropped".
  - "setFoldRegions keeps folded the regions that start on the same line".
  - "copy across a folded region includes the hidden text".
  - "another view's edit maps this view's folds".
  - "foldAll with a thousand regions on a 10k-line file" (content rows equal the shown lines; `totalRows()` consistent after unfoldAll).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `TextEdit::setFoldRegions`.
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_text_folding.cpp,*test_text_gutter.cpp,*test_text_wrap.cpp,*test_text_find_bar.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_text_folding.cpp"` (no `runtime error`).
- [ ] **Step 5: Commit.** `feat(core): TextEdit folding regions with gutter arrows, keys and indentation regions`

---

### Task 5: Anchored pop-ups, hover and the context menu

**Files:**
- Create: `src/core/text_edit_popups.cpp`, `tests/core/test_text_popups.cpp`
- Modify: `include/widgetbox/text_edit.hpp`, `src/core/text_edit.cpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Tasks 1-4; `Popup::openNear`, `Popup::closed`, `Popup::isOpen`, `Placement`, `Menu` (`aboutToOpen`, `addAction`, `addSeparator`, `clear`), `Widget::setContextMenu`, `Context::addTimer`.
- Produces: TextEdit `caretRect`, `openPopupAt`, `closePopups`, `Signal<TextPosition, Rect> hoverRested`, `Signal<> hoverEnded`, `Signal<> viewChanged` (with `onHoverRested`, `onHoverEnded`, `onViewChanged`), `Menu& contextMenu()`, `static constexpr double kHoverSeconds = 0.5;` per Decisions "Anchored pop-ups".

- [ ] **Step 1: Write the failing tests** (`test_text_popups.cpp`):
  - "rectAt honours a caret's row affinity at a wrapped row's break" (binding, 2e-1 Task 5 ruling: a position at a soft break with the caret's trailing affinity gives the end of the earlier row, otherwise the start of the next; `caretRect()` follows the primary caret's affinity, so a popup opened at the caret sits under the drawn caret). Fix `rectAt` (it takes the affinity: an overload or a defaulted parameter) before `caretRect` and `openPopupAt` use it.
  - "openPopupAt places the popup below the position's rect" (the popup's top is the row's bottom; x at the cluster's left).
  - "a popup at the last visible row flips above".
  - "openPopupAt answers null for a position outside the view".
  - "a popup follows its position through scrolling and edits" (scroll by 2 rows: the popup moved up 2 rows after the next update; typing before the position on its line: it moved right one cell).
  - "a popup closes when its position leaves the view".
  - "the TextEdit keeps focus while a popup is open" (typing still edits).
  - "Escape closes the popup before collapsing carets" (two carets, a dismissible popup: first Escape closes it, carets kept; second collapses).
  - "hover rests after half a second and reports the cluster" (`hoverRested` once with {1, 4} and its rect; not during a drag).
  - "typing ends the hover" (and moving to another cluster, leaving, scrolling: one `hoverEnded` each after a rest).
  - "viewChanged follows scrolls and edits".
  - "the context menu offers the editing actions and the host's items" (a host `aboutToOpen` handler adds "Go to Definition" after Select All; read-only hides Cut and Paste).
  - "a right click outside the selection moves the caret".
  - "removing the TextEdit from a hoverRested handler is safe".
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `TextEdit::openPopupAt`.
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_text_popups.cpp,*test_popup.cpp,*test_menu.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_text_popups.cpp"` (no `runtime error`).
- [ ] **Step 5: Commit.** `feat(core): TextEdit anchored pop-ups through openNear, hover rest and the context menu`

---

### Task 6: Input plug-ins and the edit API

**Files:**
- Create: `src/core/text_edit_plugins.cpp`, `tests/core/test_text_plugins.cpp`
- Modify: `include/widgetbox/text_edit_hooks.hpp`, `include/widgetbox/text_edit.hpp`, `src/core/text_edit.cpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Tasks 1-5; 2e-1's edit paths.
- Produces: `class TextEditPlugin`; TextEdit `addPlugin`, `removePlugin`, `plugins`, `applyEdits`, `insertText`, `typeText`, per Decisions "Input plug-ins".

- [ ] **Step 1: Write the failing tests** (`test_text_plugins.cpp`; test-only plug-ins: a bracket pairer, an indent keeper, a recorder):
  - "a textInput plug-in pairs a bracket in one undo step with the typing" (type `"f("`: `"f()"`, caret before `)`; one undo → `""`).
  - "typing the closer over an auto-inserted one moves past it" and "Backspace between a pair removes both" (through `keyDown`).
  - "an Enter plug-in keeps the indentation at every caret" (two carets on `"  a"` and `"\tb"`).
  - "plug-ins run by priority and the first true consumes" (priorities 10 and 0: 10 first; ties in add order).
  - "keyDown is not called while composing" and "textInput sees IME commits".
  - "pointerDown with Primary is offered before the caret moves" (the recorder sees {2, 3}; consumed: the caret did not move).
  - "the edited hook runs once per event before the edited signal" and "an edit from the edited hook joins the event's edit" (one `edited`, one undo step: the hook's edit after an Enter is recorded with `EditMerge::Join`).
  - "a typing run with a plug-in edit after each letter is one undo step" (a recorder that inserts and removes a marker after each typed letter through `applyEdits`: type "abc", one undo → `""`).
  - "typeText by code emits edited once and applyEdits and insertText by code emit nothing".
  - "applyEdits by code emits nothing and is one undo step" (a formatting-style call with 50 edits).
  - "applyEdits is refused in read-only mode".
  - "a throwing keyDown propagates and the next key works".
  - "a plug-in removing itself from textInput is safe" (not called again; `detached` once).
  - "removing the TextEdit from a hook is safe" (ASan).
  - "typeText from textInput throws a logic error".
  - "adding a plug-in twice throws".
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `TextEditPlugin`.
- [ ] **Step 3: Implement** as specified: inside an input event, every recorded edit after the event's first uses `EditMerge::Join` (no per-event undo group).
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_text_plugins.cpp,*test_text_edit_editing.cpp,*test_text_multicursor.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_text_plugins.cpp"` (no `runtime error`).
- [ ] **Step 5: Commit.** `feat(core): TextEdit input plug-ins for keys, typed text and presses, with a public edit API`

---

### Task 7: The property grid's multi-line string editor

**Files:**
- Create: `tests/core/test_property_text_editor.cpp`
- Modify: `src/core/property_editors.cpp`, `include/widgetbox/property_grid.hpp` (documentation of the `"text"` key)

**Interfaces:**
- Consumes: Task 6 (an internal plug-in for Primary+Enter), 2e-1's `TextEdit`, 2d-2's `PropertyEditorContext` (`apply`, `value`, `mixed`, `readOnly`), the built-in editor registry.
- Produces: the built-in editor key `"text"` per Decisions "The property grid's multi-line string editor"; `PropertyGrid::hasEditor("text")` is true.

- [ ] **Step 1: Write the failing tests** (`test_property_text_editor.cpp`; 2d-2's `Thing` with a `std::string notes` described with `editor = "text"`):
  - "the text editor shows a multi-line value and grows to eight rows" (3 lines: 3 rows high; 20 lines: 8 rows, scrolling).
  - "blur commits the text as one edit" (`set` once per object, label `"Edit Notes"`, `editBegun`/`editEnded(true)` once).
  - "Primary+Enter commits and Enter inserts a line break".
  - "Escape with changed text restores it and bubbles otherwise".
  - "Tab leaves the editor".
  - "a mixed value shows the placeholder dash and typing sets every object".
  - "refresh leaves a focused editor with changed text alone".
  - "a committed text edit is one undo entry" (with `setUndoStack`).
  - "read-only rows make the editor read-only".
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); the rows show "No editor for 'text'".
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_property_text_editor.cpp,*test_property_editors.cpp,*test_property_grid.cpp,*test_property_undo.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_property_text_editor.cpp"` (no `runtime error`).
- [ ] **Step 5: Commit.** `feat(core): a multi-line "text" editor for the property grid`

---

### Task 8: The 2f contract test and the typing budget with every hook loaded

**Files:**
- Create: `tests/core/test_text_code_contract.cpp`, `tests/core/test_text_hooks_perf.cpp`
- Modify: only where a test shows a missing hook or unbounded work: the hook sources of Tasks 1-6 (a missing hook is added there with its own test)

**Interfaces:**
- Consumes: everything above, through public headers only (`#include "widgetbox/..."`), as 2f will.
- Produces: no planned API. The contract test is the design's "If `widgetbox::code` can't be built from the public hooks alone, the hooks are incomplete" made executable; each case is one row of Decisions "What 2f needs".

- [ ] **Step 1: Write the contract tests** (`test_text_code_contract.cpp`; a toy C-like lexer with one state bit (inside a `/* */` comment), keyword, number, string and comment classes):
  - "an incremental highlighter re-lexes from the changed line until the state matches" (10 000 lines lexed lazily from `visibleLinesChanged` and an idle timer; typing a letter on line 5000 re-lexes 1 line; typing `/*` on line 10 re-lexes to the end of the file; closing it with `*/` re-lexes until the state matches again; the spans on screen are right after each).
  - "auto-indent and bracket pairing work as plug-ins" (Enter after `{` indents one more level; `(` pairs).
  - "a completion list opens at the word start and takes its keys" (a `ListView` in a dismissible `Popup` via `openPopupAt`; Down moves its highlight while the TextEdit keeps focus; Enter accepts through `applyEdits` (the prefix replaced; one undo step with the typing); Escape closes it; scrolling re-places it).
  - "diagnostics draw squiggles, gutter markers and tooltips" (an LSP-like list with zero-length ranges).
  - "hover and signature help open anchored cards" (`hoverRested` → a card below; `(` → a card above the caret).
  - "go-to-definition by Primary-click, F12 and the context menu" (each moves the selection to a target and reveals it).
  - "document sync sees ranges, inserted text and UTF-16 columns" (an emoji line: the `before` range's `utf16Column` and `inserted` are what an LSP `didChange` needs, in order).
  - "formatting edits apply as one undo step".
  - "semantic tokens override lexer colours through a higher layer".
  - "indentation folding regions refresh after edits".
  - Step-local check: `grep -n '#include' tests/core/test_text_code_contract.cpp` lists only `"widgetbox/..."`, doctest and standard headers.
- [ ] **Step 2: Write the budget tests** (`test_text_hooks_perf.cpp`; 10 000 lines, spans on every line from the toy highlighter, 2 000 decorations spread over the file, 1 000 gutter markers, 500 folds with 100 folded, line numbers on, the completion plug-in attached; counted as 2e-1 Task 9):
  - "typing with every hook loaded costs the visible rows and one re-lexed line" (100 keystrokes on line 5000: per keystroke at most 1 line laid out, provider calls bounded as in 2e-1, 1 line re-lexed, `spansMapped` bounded by the edited line's spans).
  - "decoration mapping touches only decorations after the edit" (an edit on line 9 990 maps at most the decorations from there on: `decorationsMapped` below 30).
  - "scrolling with every hook loaded lays out only newly visible rows".
- [ ] **Step 3: Run them.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_text_code_contract.cpp,*test_text_hooks_perf.cpp"`. A failing contract case names a missing or insufficient hook: add it in the owning task's source with a test there, and record it in the Revision log; a failing budget names unbounded work: fix it without changing API.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), the same filter, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_text_code_contract.cpp,*test_text_hooks_perf.cpp"` (no `runtime error`).
- [ ] **Step 5: Commit.** `test(core): the code-module contract over TextEdit's public hooks, and typing budgets with every hook loaded`

---

### Task 9: The hooks in the editor shell; docs, dispositions, CI

**Files:**
- Modify: `examples/editor_shell/main.cpp`, `examples/theme_switcher/main.cpp`, `README.md`, `docs/guides/text-edit.md`, `docs/guides/inspector.md`, `docs/guides/theming.md`, `docs/superpowers/notes/2026-10-21-layer1a-followups.md`

**Interfaces:**
- Consumes: everything above; no new library API (a missing one is a gap in an earlier task: fix it there).
- The editor shell's Notes panel gains line numbers, a "bookmarks" gutter (a press toggles a `bookmark` marker; a host rule `GutterMarker.bookmark {foreground $primary}` in the shell's theme setup), indentation folding (`indentFoldRegions` refreshed 0.3 s after the last edit on a Context timer), a `todo` decoration layer (Highlight, tooltip "Task marker") on every `TODO`, and a `todo` span class coloured through `setSpanStyle`; the Inspector's object gains a "Description" string property with `editor = "text"`. The smoke run adds queued real input: press the bookmarks gutter on line 2 (a marker), press line 3's fold arrow (lines hidden: the content height shrank), Primary+Shift+`]` (unfolded), rest the pointer over a `TODO` for 0.6 s (the tooltip "Task marker" shows), right-click (the menu has "Copy"), Escape, click the Description editor, type a second line, Primary+Enter (the property set; Primary+Z in the shell's UndoStack restores it).
- The theme switcher's TextEdit shows line numbers, a squiggle of each diagnostic class, a highlight, a folded region and a gutter marker, so theme files style them.

- [ ] **Step 1: Extend the example and its smoke checks.** `cmake --build build-clang` (exit 0); `ctest --test-dir build-clang -R example_editor_shell` fails until they pass.
- [ ] **Step 2: Implement** them and the theme switcher's additions.
- [ ] **Step 3: Update the docs and the notes.** README: the hooks, release notes (`Painter::glyphRun` with per-glyph colours; the property grid's `"text"` key). `docs/guides/text-edit.md`: a section per hook (data model, mapping rules, theming classes, signals and when they fire, plug-in order and the edit API, pop-up tracking), and "Building a code module" with Decisions' 2f table. `docs/guides/inspector.md` section 5: the `"text"` key. theming.md: TextEdit's new parts (`gutter`, `line-number`, `line-number-current`, `fold-marker`, `fold`) and the virtual types `TextSpan.<class>`, `TextDecoration.<class>` (`error`, `warning`, `info`, `hint`, `highlight`, `box`), `GutterMarker.<class>` (`error`, `warning`, `info`, `breakpoint`), and which Style fields each reads. Notes: a "From Layer 2e-2" section (Done list, rulings in force, the out-of-scope list); update in place the 2d-2 row "A multi-line string editor" and 2d-1's `Popup::openNear` line with "done in 2e-2".
- [ ] **Step 4: Verify.** `grep -nE '(->|\.)(measure|arrange)\(' src/core/text_*.cpp`: only the cached forms; `grep -nE 'plugin|Plugin' src/core/text_edit_layout.cpp`: nothing (no host code from layout or paint). Then, each after its `cmake --build` exits 0: `ctest --test-dir build --output-on-failure`, `ctest --test-dir build-clang`, `ctest --test-dir build-text-asan 2>&1 | grep -c "runtime error"` (0) and the run passes, `ctest --test-dir build-asan-sdl3`, `cmake -DJOB=default -P tools/ci/run.cmake`, `cmake -DJOB=tsan -P tools/ci/run.cmake`, `cmake -DJOB=android -P tools/ci/run.cmake` (the mobile smoke still logs `textedit-ready`; the only device step).
- [ ] **Step 5: Commit.** `feat(examples): TextEdit hooks in the editor shell; docs and dispositions for Layer 2e-2`

---

## Revision log

Preflight rulings and final-review fixes are recorded here as they are applied, in the 2b-2d plans' form ("P1: what changed (where)").

2e-1 final review amendments (applied with the 2e-1 final fix wave, before this plan starts):
- `EditMerge::Join` (2e-1 `text_document.hpp`): Decisions "Edit API" and Task 6 record an input event's later edits (plug-ins' and the `edited` hook's) with Join instead of wrapping each event in `beginUndoGroup`/`endUndoGroup`, which end typing runs; with the wrap, "a textInput plug-in pairs a bracket in one undo step with the typing" and "an edit from the edited hook joins the event's edit" could not both pass. Task 6 gained a test for a typing run with a plug-in edit after each letter.
- The `edited` rule (2e-1 `text_edit.hpp`): user gestures and the public edit commands emit it, setText, appendText and document edits by code do not. Decisions "Edit API" now places the new calls: `typeText` emits it (a public typing command), `applyEdits` and `insertText` by code do not; Task 6 tests it.
- Task 5 Step 1 carries the binding 2e-1 Task 5 ruling as its first test: `rectAt` honours caret affinity before `caretRect` and `openPopupAt` use it.
- `visibleLines()` is half-open (first line, one past the last), as the code's `Impl::visibleLines`; Decisions "Styled ranges" said inclusive.

Carried from the 2e-1 final re-review (2026-10-27), binding on 2e-2:

- R1 (Task 6): `EditMerge::Join` joins the newest group even across a caret jump (`breakUndoMerge`) or a `beginUndoGroup`. State this in the `EditMerge` comment, and have `TextEdit::applyEdits(..., Join)` called outside an input event record as `Never`; one test.
- R2 (Task 9 docs): when a search slice's budget is below a line's hash cost, the search advances one position per call (the find bar's 1,000,000-step slice reaches this only on a single line above about 64 MB); one sentence in the guide's limits.

Preflight rulings P1-P19 (`.superpowers/sdd/2026-10-26-layer2e2-text-edit-hooks/preflight.md`, accepted as written on 2026-10-27; each binds the tasks it names). Plan-breaking ones resolved:

- P2: a span's font family is a chunk boundary; the chunk is measured and shaped in that family and its hash includes the family; colour-only spans touch paint only (Task 1).
- P6: the popup placement test expects `top == rowBottom + popup.gap()` (Task 5).
- P15: the smoke moves focus out of the Description TextEdit (or uses the toolbar's Undo) before undoing through the shell's UndoStack (Task 9).
- Others: P1 Files lists; P3 pushed data cleared on reset/setDocument; P4 `contextMenuOpening` signal instead of a public `contextMenu()`; P5 `Popup::moveNear` (non-raising); P7 overlapping applyEdits throws and changes nothing; P8 hook/signal order; P9 DispatchGuard on the new public calls; P10 R1/R2 as steps; P11 decoration mapping stops early when the line delta is 0; P12 contract highlighter re-lexes synchronously in `changed`; P13 contract-test includes and completion-list presses; P14 the "text" property editor mirrors PropertyTextField; P16 highlight colour token; P17 window-shrink popup test; P18 span edge mapping; P19 gutter API edge cases.
- Task 7 review (2026-10-27): P14 amended — the "text" editor owes its commit on `focusWithinChanged(false)` (not `blurred`), so its own find bar does not commit mid-edit; menus and popups anchored at the editor do not count as leaving it. `detail::propertyEditorReadOnlyChanged` (property_grid_internal.hpp) refreshes editors on `PropertyGrid::setReadOnly`. The editor's context menu carries the grid's row actions (Copy value, Paste value, Reset to Default, array items) through `contextMenuOpening`.
- Task 8 review (2026-10-27): P13 amended — the contract's toy lexer, highlighter and completion live in one shared tests/core header that includes public headers only (the include grep covers it). A completion accept is recorded with `EditMerge::Typing` (Join as an event's first edit is a separate step by design); with several carets the accept edits every caret.

Final review (2026-10-27), one fix wave (de59ab4) plus a controller fix: `TextEdit::setEditMenu(bool)` (off: no own menu, host and ancestor menus open over the text as in 2e-1; the gutter still opens none); a pending `gutterPressed` is emitted before a hook's exception propagates; a plug-in consuming a secondary press suppresses that click's menu; a rested hover ends when the view moves another cluster under the pointer; docs (go-to-definition row, paint order, `rectAt(p, trailing)` note). Controller: `setEditMenu(false)` while the own menu is open closes it first, so focus returns to the TextEdit. Span storage per line recorded as a 2f follow-up.
