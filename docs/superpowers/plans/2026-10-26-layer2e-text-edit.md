# WidgetBox Layer 2e-1: TextEdit, the General Multi-line Text Editor (storage, editing, multi-cursor, undo, wrapping, find and replace) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A general multi-line text editor, `TextEdit`, usable on its own for logs, consoles, notes and descriptions: a `TextDocument` stored in a piece table that stays fast on large files, editing with IME composition, the clipboard and read-only mode, multiple cursors and column selection, undo and redo with grouping (TextEdit's own history, design "Undo"), soft wrapping with a tailored UAX #14 subset, and find and replace with literal, whole-word and (linear-time) regular-expression search, typing in a 10k-line file bounded by the visible rows. The public extension hooks (styled ranges, decorations, gutters, folding, anchored pop-ups, input plug-ins), the property grid's multi-line string editor and the contract test for `widgetbox::code` follow in **2e-2** (`2026-10-26-layer2e2-text-edit-hooks.md`), built on this plan's document and view.

**Architecture:**
- **Model and view.** `TextDocument` (no widget, no Context) owns the text: a piece tree (a balanced tree of pieces over an original and an append buffer, each node carrying its subtree's bytes and line breaks, each buffer its line-start index), LF-only lines with the file's line ending remembered, `TextChange` notifications and the undo history. `TextEdit` is a view: it holds a `std::shared_ptr<TextDocument>` (two views may share one), its selections, its layout caches and the find state.
- **A virtual ScrollArea.** `TextEdit` derives from `ScrollArea` as `ItemView` does (`measureContent`, `placeContent`, `translatesOnScroll() == false`); it has no child per line. Only the rows in the viewport are laid out and painted. A line is laid out as *segments* of at most `kChunkBytes` 2048 bytes (so every shaped run fits `TextCache`), each with its own `FontProvider::caretStops`; wrapping splits segments into visual rows, and a `RowMap` (per-line row counts in a Fenwick tree, 0 for a hidden line, which 2e-2's folding uses) maps lines to rows.
- **Search without std::regex.** A small Pike-VM regular-expression engine (linear in text × pattern, no backtracking, no recursion on input) in `text_search.hpp`, matching within one line; the find bar is a composite of 2a-2d widgets placed over the viewport.

**Tech Stack:** C++26 mode (common subset), CMake 4.4, Ninja, doctest 2.4.12, SDL 3.4.18. Compilers: GCC 16.2, Clang 23, NDK r30.

**Spec:** `docs/superpowers/specs/2026-10-24-layer2-editor-kit-design.md` (§2 goal 4 "Core: `TextEdit`, a general multi-line text editor widget. It has fast storage for large files, multiple cursors and selections, undo and redo, find and replace, and read-only mode, and it works for logs, consoles, notes and descriptions" (the hooks are 2e-2); §3 "Language intelligence on mobile" (TextEdit itself works there); §4 "Typing in TextEdit … lags on a 10k-line file", "breaks Layer 1 guarantees"; §5 constraints; §6 "2e — Text editor: core TextEdit: text storage that scales (piece table); multi-cursor editing, undo and redo, find and replace", "Undo" ("TextEdit and TextField keep their own undo stacks"); §8 "TextEdit … tested for behaviour …, checked under the memory and thread checkers, … typing in a 10k-line file, … within a frame budget on desktop"; §9 "The text storage structure, as long as edits stay fast on large files"), under `docs/superpowers/specs/2026-10-21-widgetbox-design.md` (§6.4 lifetime and callbacks, §6.6 text: UTF-8 throughout, IME/composition-aware, right-to-left through HarfBuzz; §6.7 theming; §7 Layer 2 "multi-line text editor"; Android and iOS must run). Scope inputs: the 2e rows of `docs/superpowers/notes/2026-10-21-layer1a-followups.md` (multi-line editing; UAX #9 and UAX #14, "2e: TextEdit wrapping and caret movement need them"; full UAX #29) and its "From Layer 2d-1"/"From Layer 2d-2" sections (`Popup::openNear` for caret pop-ups; the multi-line string editor through `PropertyGrid::setEditor`); the Disposition table at the end is shared with 2e-2. **Depends on** 2a-2d, merged on `main`; their Decisions and Global Constraints apply unchanged. Interfaces below are written against the merged headers (`text.hpp`, `text_cache.hpp`, `font.hpp`, `detail/text_layout.hpp`, `text_field.hpp`, `painter.hpp`, `scroll_area.hpp`, `widget.hpp`, `event.hpp`, `command.hpp`, `context.hpp`, `backend.hpp`, `theme.hpp`, `popup.hpp`, `widgets.hpp`, `item_view.hpp`).

## Global Constraints

- Everything in 2d-2's Global Constraints, verbatim: the C++26 subset and the iOS 15 bans (no `std::filesystem`, `std::format`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `expected`), and no C++23 library feature missing from the NDK's or Apple's libc++ (heterogeneous `erase`/`find` on standard containers included: erase by iterator or by a `std::string` key, as 2d-1 Task 11 ruled), MIT and no new dependency, no OS calls in core (only `src/sdl3/` touches SDL), ASCII public headers (`\u` escapes in `.cpp`), `-Werror`, single-threaded UI with safe removal from any handler, doctest with no `;` in test names (ctest splits names on it and configure rejects them), layout units, counted (not timed) performance tests.
- **No enumerator named `None`** (X11 macro; `tests/core/test_hostile_macros.cpp`): this plan uses `WrapMode::Off`, `EditMerge::Never`, `LineEnding::Lf`.
- **Theme rules:** each task that adds built-in rules adds them in the same task to `src/core/themes_builtin.cpp` (`addRules`), `examples/theme_switcher/themes/widgets.wbtheme` (same order, tokens as `$name`) and `kBuiltinTriples` in `tests/core/test_theme_file_examples.cpp`. Rules below use the 2c/2d plans' shorthand; `highlight` is `alpha(primary, 0x33)`, `selection` is `alpha(primary, 0x66)`, `hoverMix`/`pressMix` are addRules' locals.
- **Layout rule:** new containers use `measureCached`/`arrangeCached`; `measure` and `arrange` (and `measureContent`/`placeContent`) run no user code. Signals are emitted from handlers or `afterLayout()`, never from `measure`/`arrange`/`paint`. Public setters emit nothing (as `TextField::setText`).
- **Fluent helpers:** every public `Signal` has an `onName` helper returning the declaring class; subclasses re-declare inherited setters and helpers they expose, returning their own type (`setTooltip` everywhere; `TextEdit` re-declares `setScrollOffset`).
- **Target:** all of 2e lives in `widgetbox::core` (the 2d-1 packaging ruling; `widgetbox::editor` is retired). Only 2f's code module is a separate target (`widgetbox::code`).
- **Builds:** `build` (GCC, SDL3 off), `build-clang` (Clang, SDL3, examples), `build-text-asan`, `build-asan-sdl3`. Every verification step first runs `cmake --build <dir>` and confirms it exited 0: a failed reconfigure or build leaves stale binaries that still pass. Each task runs its own files with `build/tests/widgetbox_core_tests -sf="*test_a.cpp"` (the `=` form; the space form silently filters nothing) and then the whole suite; ASan runs use `build-text-asan/tests/widgetbox_core_tests -sf="*test_a.cpp"`; real-font tests run `build-clang/tests/widgetbox_text_tests -sf="*test_a.cpp"`; SDL tests are filtered with `-R sdl3`. Sanitizer output is grepped for `runtime error` (UBSan prints and continues): `... 2>&1 | grep -c "runtime error"` must print 0.
- **SDL tests and smoke runs** use `SDL_VIDEODRIVER=offscreen`; nothing in this plan opens a window on the user's desktop.
- **Android:** only through `cmake -DJOB=android -P tools/ci/run.cmake` or `tools/mobile/android_smoke.sh` (port 5580). Never a bare `adb`; never emulator-5554, emulator-5556 or device 3B15AB00E3K00000. Never push.
- **Text in core:** core never includes FreeType or HarfBuzz; TextEdit measures only through `Context::fonts()` (`FontProvider`) and `Context::textCache()`. Tests in `tests/core` use `MonoTestFont` (a code point advances `0.6 * size`, lines are `1.2 * size`: 8.4 and 16.8 at the default 14); behaviour that depends on real shaping (clusters, marks, right-to-left) is tested in `tests/text` with `FontSystem`.
- **Positions:** a `TextPosition` column is a byte offset in the line's UTF-8; every position TextEdit stores or reports is on a code-point boundary, and every caret TextEdit places by input is on a caret stop.

## Review Focus

1. **Hostile text** (invalid UTF-8, NUL and other control bytes, lone CR and CRLF line endings, a 1 MB single line, 1 000 000 empty lines, a combining mark or a ZWJ emoji sequence at the caret, right-to-left text). Nothing crashes, invalid bytes become U+FFFD, the caret never lands inside a cluster or a code point, Backspace removes a whole cluster, and a megabyte line costs a bounded number of segments per keystroke near its end. Tests: Task 1, "setText normalises CR and CRLF and replaces invalid UTF-8", "a million empty lines index in one pass"; Task 3, "control characters keep their bytes and draw nothing"; Task 3 (text), "the caret never stops inside a cluster with real shaping", "Left and Right move logically through a right-to-left run"; Task 9, "a one-megabyte line is laid out in segments and typing at its end re-lays one".
2. **The document changing under an interaction** (a programmatic edit or `setText` while the user drags a selection, composes with the IME, has several carets or the find bar open; a second view editing a shared document; `setDocument` mid-drag). Carets and anchors map through the change, the composition ends, the drag stays valid or ends, find results re-search only changed lines. Tests: Task 4, "a programmatic edit during composition ends the composition"; Task 3, "setDocument during a selection drag ends the drag"; Task 6, "an edit in another view sharing the document maps this view's carets"; Task 8, "an edit while the find bar is open re-searches only the changed lines".
3. **Undo grouping across gestures** (a typing run, a Backspace run, a paste, an IME commit, typing at five carets, Replace All of 10 000 matches, an unrecorded `appendText` between them). Each is one undo step that restores the selections it began with; an unrecorded edit clears the history rather than corrupting it. Tests: Task 2, "an unrecorded edit clears the history"; Task 4, "a typing run is one undo step and a caret move ends it", "an IME composition draws inline and its commit is its own undo step"; Task 6, "typing at five carets is one undo step that restores the five carets"; Task 8, "Replace All is one undo step".
4. **Patterns that would hang or crash a backtracking engine** (`(a*)*b` on 10 000 a's, 1 000 nested groups, `a{1000}{1000}`, an unterminated class, `\` at the end, an empty pattern, `^`/`$` and other empty matches, non-ASCII under case-insensitive search). Search is linear in text × pattern, refuses oversized programs with a message, never recurses on input, stops at a step budget with "complete == false", and skips empty matches. Tests: Task 7, "a catastrophic pattern runs in linear steps", "deep nesting and huge repeats are refused with a message", "empty matches are skipped", "invalid patterns report where"; Task 8, "an invalid pattern shows its message and no matches".
5. **Resize, wrap and scroll interplay** (the width changing while scrolled to line 5000 of a wrapped document, a 1-unit-wide viewport, the caret at the last line after Enter, estimates refined while the user scrolls, wrapping toggled with a selection). The first visible line stays put, the caret stays visible after every edit, every line keeps at least one row, and estimates never move the view. Tests: Task 5, "changing the width keeps the first visible line", "a one-unit viewport gives one caret stop per row", "refining estimates above the view does not move it", "Enter at the last line keeps the caret visible".

---

## Decisions

- **Staging.** Design §6 lists 2e as one stage (piece table; multi-cursor editing, undo and redo, find and replace; the extension hooks). Like 2a-2d it is split: 2e-1 (10 tasks) is the document and a complete editor (everything goal 4 lists before "Its public extension hooks"), usable for logs, consoles, notes and descriptions; 2e-2 (9 tasks) is the six hooks, the property grid's multi-line editor, the hooks' performance test and a contract test that builds 2f's needs from the public API alone.
- **Packaging.** Core (the 2d-1 ruling). New public headers: `text_document.hpp`, `text_edit.hpp`, `text_search.hpp`. Internal: `src/core/text_segment.hpp` (word classes and line-break opportunities, shared with TextField), `src/core/text_edit_detail.hpp` (RowMap, line layouts), tested through `tests/core` with P1's include path from 2c-1.
- **TextDocument** (`text_document.hpp`; design §9 "text storage … fast on large files", §6 "piece table").
  - Types: `struct TextPosition { std::size_t line = 0, column = 0; friend auto operator<=>(const TextPosition&, const TextPosition&) = default; };` `struct TextRange { TextPosition start, end; bool empty() const; };` (APIs normalise `start <= end`) `struct TextSelection { TextPosition anchor, caret; TextRange range() const; bool empty() const; };` `enum class LineEnding { Lf, CrLf };` `enum class EditMerge { Never, Typing, Deleting };` `struct TextReplace { TextRange range; std::string text; };` `struct TextChange { TextRange before; TextRange after; std::string_view removed, inserted; std::uint64_t revision; };` (the views are valid during the signal only).
  - Storage: a piece tree. Two buffers, the original (`setText`) and an append-only add buffer, each with a `lineStarts` vector (offsets after each `'\n'`, appended as the buffer grows). A piece is (buffer, start, length, first and last index into that buffer's `lineStarts`), so a line inside a piece is found in O(1) after the tree descent. The tree is a treap with deterministic priorities (a 64-bit mix of a node counter, so runs are reproducible), split and merged by byte offset and by line, each node holding its subtree's bytes and `'\n'` count. Every lookup and edit is O(log pieces) plus the bytes touched; `text()` is O(bytes). An edit that appends exactly at the end of the last piece made from the add buffer's tail extends that piece instead of adding one (typing adds no pieces). `compact()` rewrites the whole text into one original piece and clears nothing else (hosts may call it after a load-and-edit burst; never called implicitly).
  - Normalisation (`setText`, every inserted text): `"\r\n"` and lone `'\r'` become `'\n'`; each byte that does not start a valid UTF-8 sequence becomes U+FFFD (as `detail::decodeUtf8` reads them); every other byte, NUL and other controls included, is kept. `setText` records `lineEnding()` as `CrLf` when its first line break was `"\r\n"`, else `Lf`; `textWithLineEndings()` writes it back. Positions are clamped (`clamp`): the line to `lineCount() - 1`, the column to the line's length and then back to a code-point boundary.
  - Edits: `std::vector<TextRange> applyEdits(std::span<const TextReplace> edits, const EditOptions& options = {})`, with `struct EditOptions { EditMerge merge = EditMerge::Never; bool recordUndo = true; std::vector<TextSelection> selectionsBefore, selectionsAfter; };`. Ranges are clamped, must not overlap (touching is allowed; overlap throws `std::invalid_argument` before anything changes), are applied and emitted from the last to the first (so each `TextChange::before` is valid in the document as it is at that emission), and the call returns the inserted ranges in final coordinates in the order given. A call with only empty, no-op replacements changes nothing, emits nothing and records nothing. `TextRange replace(TextRange r, std::string_view text, EditMerge merge = EditMerge::Never)` is the one-range form.
  - Re-entrancy: an edit (or `setText`, `undo`, `redo`) from inside an `adjusting`, `changed` or `reset` handler throws `std::logic_error` ("TextDocument edited from its own change signal"); input plug-ins (2e-2) are where edits are transformed.
  - Signals: `Signal<const TextChange&> adjusting;` (for each change, just before `changed`: views map their selections, and in 2e-2 their spans, decorations, markers and folds, here, so every `changed` handler, a host highlighter's included, sees every view already consistent, whatever order handlers were connected in; host code uses `changed`) `Signal<const TextChange&> changed;` `Signal<> reset;` (after `setText`; no `changed`) `Signal<bool> modifiedChanged;` with `onChanged`, `onReset`, `onModifiedChanged` (no helper for `adjusting`).
  - UTF-16 helpers (for 2f's LSP positions): `std::size_t utf16Column(TextPosition p) const` and `TextPosition fromUtf16(std::size_t line, std::size_t units) const` (a unit inside a surrogate pair rounds down).
  - Diagnostics for counted tests: `std::size_t pieceCount() const`, `std::size_t treeHeight() const`.
- **Undo history** (design "Undo": TextEdit keeps its own). The history lives in `TextDocument`, so views sharing a document share it. Each recorded `applyEdits` is a group (its edits' inverse, its `selectionsBefore` and `selectionsAfter`); a group with `merge` Typing or Deleting merges into the previous group when that has the same merge kind, has the same number of edits, and no `breakUndoMerge()` came between (TextEdit calls it on every caret move, click, focus change and IME composition start). `std::optional<std::vector<TextSelection>> undo()` / `redo()` apply a group (emitting `changed` per edit) and return the selections to restore (`selectionsBefore` for undo, `selectionsAfter` for redo); nullopt when there is nothing. A new recorded edit clears the redo list. `setUndoLimit(n)` (default `kUndoLimit` 1000 groups, at least 1) drops the oldest. `recordUndo = false` clears the whole history (an unrecorded change would invalidate every stored position; consoles and logs append this way). `modified()` is whether the history position differs from the one `setUnmodified()` marked (an unreachable mark, after a clear or the limit dropped it, counts as modified); `modifiedChanged` fires when it flips, from the edit, undo or redo that flips it. `setText` clears the history and marks unmodified.
- **TextEdit** (`text_edit.hpp`; typeName `"TextEdit"`, `Role::TextEdit` appended after `PropertyCategory`). A `ScrollArea` subclass with no line children. Text box: `bounds()` inset by the style's padding; the gutter (2e-2) sits at its left. Measure: `{kMinContentWidth 240, rows * lineHeight}` plus the padding, where rows is `clamp(rowCount, minLines, maxLines)` from `setHeightInLines(minLines, maxLines)` (default 3, 3; `maxLines` 0 means unbounded, so a property-grid editor grows with its text). Content size (`measureContent`): the rows' height, and while wrapping is off the widest line laid out so far plus the caret width (it grows as lines are seen, as VS Code's does; `setText` resets it).
  - Document: `setDocument(std::shared_ptr<TextDocument>)` (null: a new empty document); `document()`; `setText` and `text()` forward to it. A change from any source (seen through `adjusting`) maps every selection through it (a position after the change moves with it; one inside a removed range goes to its start; a caret at the exact insertion point of a change made by another view or by code stays before the inserted text, one of this view's own edits ends after it), ends an IME composition, and invalidates the changed lines' layouts. `reset` collapses the selections to {0, 0} and ends a drag or composition.
  - Selections: `const std::vector<TextSelection>& selections() const` (sorted by position, never overlapping, never empty: at least one), `std::size_t primary() const` (the index of the primary selection, the one IME, scrolling and `caret()` follow), `TextPosition caret() const`, `TextEdit& setSelection(TextSelection)`, `TextEdit& setSelections(std::vector<TextSelection> s, std::size_t primary)` (clamped, sorted, overlapping or touching non-empty selections merged, identical carets merged; the primary follows its selection), `std::string selectedText() const` (the selections' text joined by `'\n'`), `selectAll()`. Programmatic changes emit nothing; input emits `selectionChanged` once per event.
  - Keys (while focused; Primary is Ctrl, or Cmd with `appleModifiers()`, without Alt, as TextField): Left/Right (by caret stop; Primary: by word, TextField's word classes), Up/Down (by visual row, keeping a sticky x per selection), Home (first non-blank of the row's line, then column 0 on a second press), End, PageUp/PageDown (by the viewport's rows minus one), Primary+Home/End (document ends); Shift extends. Without Shift, Left/Right on a selection collapse it to its start/end. Backspace/Delete (one caret stop or the selection; Primary: to the word edge), Enter (inserts `"\n"`), Tab (inserts the indent unit: `'\t'`, or `n` spaces after `setIndentUsingSpaces(true, n)`, `n` in [1, 16], default 4; with a selection spanning lines, indents each line it touches; Shift+Tab removes one indent unit, or a tab, or up to `n` leading spaces, from each line touched), Primary+A/C/X/V/Z, Primary+Shift+Z and Primary+Y (redo). Copy and cut with every selection empty take the whole lines of the carets (with their `'\n'`); paste inserts at the carets (a single line or many). Undo merging: typed text is `EditMerge::Typing` (an IME commit is a step of its own: `Never`), Backspace/Delete runs `Deleting`; Enter, Tab, Shift+Tab, cut, paste and the word deletions are `Never` (one step each, and they end a run). Escape: collapses several selections to the primary (consumed); closes the find bar (Task 8, consumed); otherwise bubbles. Primary+Tab and Primary+Shift+Tab are never consumed (the window's focus navigation gets them: the way out of a Tab-inserting editor); `setTabMovesFocus(true)` (and read-only mode) leave Tab and Shift+Tab to the window. Gamepad input is not consumed. A, C, V, X, Z, Y and Space with Alt alone are not consumed (TextField's rule).
  - Pointer: mouse and pen press places the caret at the nearest stop of the row under it (focusing), drag extends (auto-scrolling through `ScrollArea::autoScroll` on a 1/60 s Context timer while the pointer is past the viewport's edge), Shift+press extends, `PointerEvent::clicks` 2 selects the word, 3 the line (with its `'\n'`); the cursor is IBeam over the text box. Touch follows TextField's rules, with the ScrollArea panning: a Down is not consumed, a pan scrolls, a tap that did not pan places the caret where it lifts; touch never selects (long press: Layer 4).
  - IME: TextField's rules at the primary selection: the preedit is drawn inline in place of the primary selection, underlined, the caret at its cursor; other selections show nothing until the commit, which is typed at every selection (one undo step of its own, `breakUndoMerge()` at composition start). `textInputArea()` is the primary caret's row in the window with the caret's x. Blur, a press and any document change abandon it (`PlatformBackend::clearComposition`).
  - Read-only (`setReadOnly(true)`): caret, selection, copy, find, scrolling work; typing, cut, paste, undo, redo, Tab, Enter and the replace row are refused (keys bubble); programmatic and document edits still apply; `acceptsTextInput()` is false, so phones show no keyboard.
  - Logs and consoles: `appendText(std::string_view)` (inserts at the end with `recordUndo = false`; when the view was scrolled to the bottom before, it stays at the bottom) and `setLineLimit(std::size_t n)` (0, default: none; after an append past `n` lines, the oldest lines are removed in the same unrecorded edit).
  - Signals: `Signal<> selectionChanged;` `Signal<> edited;` (after each user edit: typing, deletion, cut, paste, undo, redo, an IME commit, Replace, Replace All; never from `setText`, `appendText` or document edits by code) with `onSelectionChanged`, `onEdited`.
  - Painting (per visible row, clipped to the text box): the `current-line` part's background across the row of each caret whose selection is empty, while focused; selections (the `selection` part's background) per segment from its stops, a selected line break shown as one space-advance past the line's end; find matches (`find-match`, `find-current`, Task 8); the glyphs (`TextCache::shape` per segment, the widget's foreground); the preedit underline; the carets (TextField's caret, 1 unit, blinking every `kCaretBlinkSeconds` 0.53 on a Context timer cancelled on blur and in the destructor). While the document is empty and unfocused or focused, the placeholder (`setPlaceholder`) is drawn in the `placeholder` part's foreground.
  - Positions and rectangles: `TextPosition positionAt(Vec2 windowPoint) const` (the nearest caret stop of the nearest row; clamped into the text box), `std::optional<Rect> rectAt(TextPosition p) const` (window layout units: the cluster's box at `p` on its row, a caret-width box at a line's end; nullopt when the row is not in the laid-out viewport), `TextEdit& revealPosition(TextPosition p)` (the least scroll that shows its row and x, applied at the next layout; input keeps the primary caret revealed).
  - Statistics for counted tests and profiling: `struct TextEditStats { std::uint64_t linesLaidOut = 0, segmentsShaped = 0, wrapLinesMeasured = 0, linesSearched = 0; };` `const TextEditStats& stats() const;` `void resetStats();`.
- **Line layout** (`text_edit_detail.hpp`). A line's layout is its segments: the line is cut into chunks of at most `kChunkBytes` 2048 bytes (at the last space or tab within the final 256 bytes of a full chunk, else at the last code-point boundary before the limit), and each chunk into rows by wrapping; a segment is one (chunk ∩ row), shaped with `TextCache::shape` and given its own `caretStops` (so painted glyphs and caret stops always agree). Shaping, kerning and tab stops restart at each segment (tabs then align to the segment's start: documented; only lines longer than 2048 bytes or wrapped rows show it). Layouts are cached per line in a vector indexed by line, shifted with line inserts and removes, bounded to `kLayoutCacheLines` 1024 laid-out lines (least recently painted dropped); a changed line drops its layout; the provider's identity or `fontsGeneration()`, the scale, the font family or size, the wrap width, or the theme dropping them clears all. Each laid-out line counts `stats().linesLaidOut`; each shaped segment `segmentsShaped`.
- **Wrapping** (notes: UAX #14 "TextEdit wrapping … need them"). `enum class WrapMode { Off, Viewport };` `setWrapMode` (default `Off`: horizontal scrolling; `Viewport`: rows break to the text box's width, vertical scrolling only; TextEdit sets the ScrollArea's directions itself). Break opportunities (`text_segment.hpp`, `bool canBreakBetween(char32_t before, char32_t after)`, a tailored subset of UAX #14): after a run of spaces or tabs (spaces hang past the edge, as `detail::breakLines`), after `-` and U+2010 when followed by a letter or digit, before and after an ideograph, kana, Hangul syllable or fullwidth form (U+2E80-U+9FFF, U+AC00-U+D7AF, U+F900-U+FAFF, U+FF00-U+FFEF, U+3040-U+30FF, U+20000-U+3FFFF); never before `)`, `]`, `}`, `,`, `.`, `;`, `:`, `!`, `?`, U+3001, U+3002, U+FF0C, U+FF0E, U+FF09, U+300D, U+300F, U+3011, nor after `(`, `[`, `{`, U+FF08, U+300C, U+300E, U+3010. A word wider than the row breaks at the last caret stop that fits, always keeping at least one stop per row. Widths come from each chunk's stops. Continuation rows start at x 0.
  - The `RowMap` holds every line's row count (Off: 1). After a width change (or a font change) every line's count is an estimate, `ceil(bytes * 0.6 * fontSize / width)` clamped to [1, bytes + 1], so the scrollbar is right on average at once; visible lines are measured exactly at each layout, and the rest are refined `kWrapBatchLines` 512 per `update()` on a 0-delay Context timer (the stop-only measurement counts `wrapLinesMeasured`), until none is estimated. Scroll anchoring: whenever row counts above the first visible row change (refinement, an edit, a width change), the offset is adjusted so the first visible line and its row index stay at the same y.
  - `RowMap` (internal): `reset(std::size_t lines, std::uint32_t rowsEach)`, `setRows(line, rows)` O(log n), `insertLines(at, n, rows)` and `eraseLines(at, n)` (rebuild the Fenwick tree in one linear pass: a line-count change costs O(lines) integer adds, about 10 µs at 10k lines), `rows(line)`, `firstRow(line)`, `totalRows()`, `std::pair<std::size_t, std::size_t> lineAtRow(std::size_t row)` (line and row within it; hidden lines (0 rows) are skipped).
- **Multiple cursors** (design "multiple cursors and selections"). Alt+click adds a caret (Alt+drag adds a selection); Alt+Shift+drag (and a middle-button drag) is a column selection: one selection per visual row between the press and the pointer, from the press x to the pointer x on each row (by x, so proportional fonts work), rows too short get a caret at their end; Shift+Alt+Up/Down add a caret on the row above/below the outermost caret at its sticky x; Primary+D selects the word at the primary caret when its selection is empty, else adds the next occurrence of the primary selection's text after the last selection (case-sensitive; whole-word when the first selection came from a word), wrapping to the start, revealed; Escape keeps only the primary. Every edit (typing, IME commit, deletion, Enter, Tab, cut, paste) applies at every selection as one `applyEdits` (one undo step, `selectionsBefore`/`After` recorded); after it, selections that touch merge. Paste with as many clipboard lines as selections puts one line in each; otherwise the whole text at each. Copy and cut join the selections with `'\n'` (empty ones contribute their whole line).
- **Search** (`text_search.hpp`; design "find and replace"; decision: regular expressions yes, without `std::regex`, which backtracks exponentially, recurses on input (libstdc++ overflows the stack on long lines), and differs between libstdc++, libc++ and MSVC).
  - `struct SearchOptions { bool caseSensitive = false, wholeWord = false, regex = false; };` `struct LineMatch { std::size_t begin = 0, end = 0; std::array<std::pair<std::size_t, std::size_t>, 10> groups{}; std::uint16_t groupMask = 0; };` (byte offsets in the line; `groups[0]` is the match; bit k set when group k took part).
  - `class SearchPattern`: `SearchPattern() = default` (matches nothing); `SearchPattern(std::string_view pattern, SearchOptions options)` (never throws); `bool valid() const; const std::string& error() const;` (e.g. "Unbalanced parenthesis at 4"); `bool empty() const;` `std::optional<LineMatch> find(std::string_view line, std::size_t from, std::uint64_t* steps = nullptr) const` (the first non-empty match starting at or after `from`; `steps` accumulates VM steps); `std::string expand(std::string_view replacement, std::string_view line, const LineMatch& m) const` (regex: `$0`-`$9` and `$&` insert groups, `$$` a dollar; literal: the replacement as is).
  - Literal mode: byte search, case-insensitive by ASCII folding. Whole word: a match must start and end on a word boundary (TextField's word classes: class 1 next to class 0 or 2, or the line's ends).
  - Regex syntax (one line; no newline matching): literals, `.` (any code point), `[...]`/`[^...]` with ranges and the escapes below, `\d \D \w \W \s \S` (ASCII digits; word class 1; class 0), `\b \B`, `^ $` (line start and end), `( )` captures 1-9 (later groups do not capture), `(?: )`, `|`, `* + ? {n} {n,} {n,m}` and their lazy forms with `?`, escapes `\\ \. \t \xHH \u{H...}` and any escaped ASCII punctuation; anything else after `\` is "Invalid escape". Compiled to a Pike VM program (threads with capture slots, leftmost-first priority as Perl and JavaScript); `kMaxProgram` 4000 instructions (a larger program, counted repeats expanded, is "Pattern too complex"), repeat counts at most `kMaxRepeat` 1000, nesting at most `kMaxNesting` 100 (the parser's depth; deeper is "Pattern nested too deeply"). Case-insensitive: ASCII folding (non-ASCII matches exactly; full Unicode case folding needs tables: open, recorded).
  - Document helpers: `struct SearchResult { std::vector<TextRange> matches; bool complete = true; };` `SearchResult findAll(const TextDocument& doc, const SearchPattern& p, std::size_t firstLine = 0, std::size_t lastLine = SIZE_MAX, std::size_t limit = kMaxMatches)` (lines in order; stops, with `complete` false, at `limit` matches (`kMaxMatches` 20000) or after `kStepBudget` 20 000 000 VM steps); `std::optional<TextRange> findNext(const TextDocument& doc, const SearchPattern& p, TextPosition from, bool forward = true, bool wrapAround = true)`. Empty matches are never results (the search moves on by one code point), so `^`, `$` and `a*` alone find nothing.
- **Find and replace** (design "find and replace"). `TextFindBar` (public, typeName `"TextFindBar"`, created by the TextEdit on first use as its child, placed `kFindBarMargin` 8 inside the viewport's top-right, `kFindBarWidth` 360 wide or the viewport's width minus the margins when narrower, not scrolled): a find `TextField` (placeholder "Find"), toggles "Aa" (case), "W" (whole word), ".*" (regex) (internal `detail::FindToggle`, a `Button` with typeName `"FindToggle"` that sets its Checked state; Alt+C, Alt+W, Alt+R while the bar has focus), a status `Label` ("3 of 120", "No results", "120+ results" when not complete, or the pattern's error, tagged `find-error`), Previous and Next buttons, a close button; the replace row (a replace `TextField`, placeholder "Replace", "Replace" and "Replace All" buttons) shows after Primary+H and never in read-only mode. TextEdit API: `TextEdit& openFind(bool withReplace = false)` (seeds the find text from a single-line primary selection, selects it, focuses the find field), `closeFind()` (focus back to the TextEdit), `bool findOpen() const`, `TextFindBar* findBar() const`, `TextEdit& setSearch(std::string pattern, SearchOptions options)`, `const std::vector<TextRange>& searchMatches() const`, `std::optional<std::size_t> currentMatch() const`, `bool findNext()`, `bool findPrevious()` (select and reveal the next or previous match from the primary caret, wrapping), `bool replaceCurrent(std::string_view replacement)` (replaces the current match when the primary selection is exactly it, then finds next), `std::size_t replaceAll(std::string_view replacement)` (one `applyEdits`, one undo step, `edited` once; returns the count). Keys: Primary+F, Primary+H, F3 / Shift+F3 (anywhere in the TextEdit), Enter / Shift+Enter in the find field, Enter in the replace field (Replace), Primary+Alt+Enter (Replace All), Escape (closes, consumed). Results are recomputed when the pattern or options change (all lines), and after an edit only for the lines the edit touched (results after it shift with the line delta), from `afterLayout()`; `stats().linesSearched` counts searched lines. Highlights: every match in view (`find-match` part background), the current one (`find-current`).
- **Out of scope, recorded:** the six hooks, the property grid's multi-line editor and their performance test (2e-2); full UAX #9 bidi (TextEdit moves in logical order and takes caret x from `caretStops`, as TextField; a bidi-correct `FontSystem` would carry over); full UAX #14 (Labels and `TextOptions::wrap` still break at spaces only) and full UAX #29 (Prepend, SpacingMark, Indic conjuncts: caret stops keep FontSystem's subset); a configurable tab width (FontProvider fixes tab stops at four space advances; only the indent unit is configurable); Unicode case folding in search; multi-line patterns and search in a selection; Apple-native text keys (Option+arrows, Cmd+arrows; for TextField and TextEdit together); overwrite mode, visible whitespace, a minimap, line move, duplicate and comment commands, snippets (2f plug-ins or host commands through 2e-2's hooks); a monospace font (TextEdit works with any font; 2f decides whether to embed one); undo across the host's `UndoStack`.

---

## File Structure

```
include/widgetbox/text_document.hpp   (new) TextPosition, TextRange, TextSelection, LineEnding, EditMerge, TextReplace,
                                      TextChange, EditOptions, TextDocument
include/widgetbox/text_edit.hpp       (new) WrapMode, TextEditStats, TextFindBar, TextEdit
include/widgetbox/text_search.hpp     (new) SearchOptions, LineMatch, SearchPattern, SearchResult, findAll, findNext
include/widgetbox/widget.hpp          Role::TextEdit
include/widgetbox/widgetbox.hpp       includes the new headers
src/core/text_document.cpp (new)      piece tree, lines, positions, edits, history
src/core/text_segment.hpp, text_segment.cpp (new)  charClass (moved from text_field.cpp), canBreakBetween
src/core/text_edit_detail.hpp (new)   RowMap, LineLayout, Segment
src/core/text_edit.cpp (new)          widget, selections, keys, pointer, IME, clipboard
src/core/text_edit_layout.cpp (new)   segments, wrapping, RowMap, anchoring, painting
src/core/text_search.cpp (new)        literal search, regex parser and Pike VM
src/core/text_find_bar.cpp (new)      TextFindBar, FindToggle, find state
src/core/text_field.cpp, themes_builtin.cpp
CMakeLists.txt (library sources are listed; tests are globbed)
tests/core/test_text_document.cpp, test_text_history.cpp, test_text_edit.cpp, test_text_edit_editing.cpp,
  test_text_wrap.cpp, test_text_multicursor.cpp, test_text_search.cpp, test_text_find_bar.cpp,
  test_text_edit_perf.cpp (new); test_theme_file_examples.cpp
tests/text/test_text_edit_shaping.cpp (new)
examples/editor_shell/main.cpp, examples/theme_switcher/main.cpp, examples/theme_switcher/themes/widgets.wbtheme,
  tests/mobile/smoke_app.cpp
README.md, docs/guides/theming.md, docs/guides/text-edit.md (new), docs/superpowers/notes/2026-10-21-layer1a-followups.md
```

---

### Task 1: TextDocument: the piece tree, lines, positions and edits

**Files:**
- Create: `include/widgetbox/text_document.hpp`, `src/core/text_document.cpp`, `tests/core/test_text_document.cpp`
- Modify: `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: `detail::decodeUtf8` (`detail/text_layout.hpp`), `Signal`.
- Produces (text_document.hpp): the types of Decisions "TextDocument"; `class TextDocument` with `TextDocument();` `explicit TextDocument(std::string_view text);` `void setText(std::string_view text);` `std::string text() const;` `std::string text(TextRange r) const;` `std::string textWithLineEndings() const;` `LineEnding lineEnding() const;` `void setLineEnding(LineEnding);` `std::size_t lineCount() const;` `std::size_t length() const;` `std::string lineText(std::size_t line) const;` `void lineText(std::size_t line, std::string& out) const;` `std::size_t lineLength(std::size_t line) const;` `std::size_t offsetOf(TextPosition p) const;` `TextPosition positionOf(std::size_t offset) const;` `TextPosition clamp(TextPosition p) const;` `TextPosition endPosition() const;` `std::size_t utf16Column(TextPosition p) const;` `TextPosition fromUtf16(std::size_t line, std::size_t units) const;` `std::vector<TextRange> applyEdits(std::span<const TextReplace> edits, const EditOptions& options = {});` `TextRange replace(TextRange r, std::string_view text, EditMerge merge = EditMerge::Never);` `std::uint64_t revision() const;` `void compact();` `std::size_t pieceCount() const;` `std::size_t treeHeight() const;` signals `adjusting`, `changed`, `reset`, `modifiedChanged` and the `onX` helpers of the last three. (`EditOptions` and the history members are declared here; Task 2 implements the history, and until then `recordUndo` is ignored.)

- [ ] **Step 1: Write the failing tests** (`test_text_document.cpp`):
  - "an empty document has one empty line" (`lineCount() == 1`, `lineText(0) == ""`, `endPosition() == {0, 0}`).
  - "setText normalises CR and CRLF and replaces invalid UTF-8" (`"a\r\nb\rc\xFFd"` → `text() == "a\nb\nc\xEF\xBF\xBDd"`, `lineCount() == 3`, `lineEnding() == CrLf`, `textWithLineEndings() == "a\r\nb\r\nc\xEF\xBF\xBDd"`; NUL and `\x01` bytes are kept).
  - "offsets and positions convert both ways" (every offset of a 3-line text round-trips; `positionOf(length()) == endPosition()`).
  - "clamp keeps positions on code-point boundaries" (line `"x€y"`, the euro sign at bytes 1-3: `{0, 2}` clamps to `{0, 1}`; a line past the end clamps to the last line's end).
  - "replace inserts, deletes and replaces across lines" (inserting `"x\ny"` in the middle of line 1 of `"ab\ncd\nef"` gives 4 lines; deleting `{0,1}`-`{2,1}` gives `"af"`; the returned range is the inserted text's final range).
  - "applyEdits applies from the last range and returns final ranges in the given order" (two inserts on lines 0 and 2: `changed` fires twice, line 2's first, each `before` valid at its emission; the returned ranges in input order).
  - "overlapping edits throw and change nothing".
  - "a no-op edit emits nothing and keeps the revision".
  - "changed carries removed and inserted text and the revision".
  - "adjusting fires before changed for each change" (a `changed` handler connected before an `adjusting` one still runs after it, per change).
  - "editing from a changed handler throws a logic error" (the handler's `replace` throws `std::logic_error`; the document holds only the outer edit).
  - "utf16 columns count surrogate pairs" (`"a\U0001F600b"`: `utf16Column({0, 5}) == 3`; `fromUtf16(0, 2)` rounds down to `{0, 1}`).
  - "typing at the end of an append-buffer piece adds no piece" (1000 single-character `replace` calls at the caret after one insert: `pieceCount()` unchanged).
  - "a million empty lines index in one pass" (`setText(std::string(1000000, '\n'))`: `lineCount() == 1000001`, `lineText(500000) == ""`, an insert at line 999999 updates `lineCount()`).
  - "ten thousand random edits match a std::string model" (a seeded `std::mt19937` (`seed 2e1`): random inserts with newlines, deletes and replaces against a plain `std::string` mirror; after each, `text()` matches, `lineCount()` matches the mirror's newline count + 1, and every 97th step every line's `lineText` matches; finally `treeHeight() <= 4 * log2(pieceCount() + 1) + 4`).
  - "compact keeps the text and leaves one piece".
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `widgetbox/text_document.hpp`.
- [ ] **Step 3: Implement** the piece tree and the API as specified (Decisions "TextDocument"): the treap's split and merge are iterative or bounded by the tree height (never by text length); line lookups descend by `'\n'` counts and finish in the piece's `lineStarts` slice.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_text_document.cpp"`, the whole suite, `cmake --build build-text-asan` (exit 0), `build-text-asan/tests/widgetbox_core_tests -sf="*test_text_document.cpp" 2>&1 | grep -c "runtime error"` prints 0 and the run passes.
- [ ] **Step 5: Commit.** `feat(core): TextDocument: a piece tree with a line index, normalised UTF-8 and batched edits`

---

### Task 2: The undo history: groups, merging, limits and the modified state

**Files:**
- Create: `tests/core/test_text_history.cpp`
- Modify: `include/widgetbox/text_document.hpp`, `src/core/text_document.cpp`

**Interfaces:**
- Consumes: Task 1.
- Produces (TextDocument): `bool canUndo() const;` `bool canRedo() const;` `std::optional<std::vector<TextSelection>> undo();` `std::optional<std::vector<TextSelection>> redo();` `void breakUndoMerge();` `void clearHistory();` `void setUndoLimit(std::size_t n);` `std::size_t undoLimit() const;` `std::size_t undoCount() const;` `std::size_t redoCount() const;` `bool modified() const;` `void setUnmodified();` `static constexpr std::size_t kUndoLimit = 1000;` per Decisions "Undo history".

- [ ] **Step 1: Write the failing tests** (`test_text_history.cpp`):
  - "undo and redo restore text and return the recorded selections".
  - "Typing edits merge until breakUndoMerge" (three Typing inserts: one undo restores the text before all three; after `breakUndoMerge()`, a fourth is its own step).
  - "edits of different merge kinds or edit counts do not merge" (Typing then Deleting; one edit then two).
  - "a new edit clears redo".
  - "the limit drops the oldest groups" (`setUndoLimit(3)`, five groups: `undoCount() == 3`).
  - "an unrecorded edit clears the history" (`recordUndo = false`: `canUndo()` false; `modified()` true).
  - "modified follows the unmodified mark through undo and redo" (`setUnmodified()`, an edit: `modifiedChanged(true)`; undo: `modifiedChanged(false)`; redo: true; a mark dropped by the limit stays modified).
  - "undo emits changed for each inverted edit" (a two-edit group: two `changed`, the document consistent at each).
  - "setText clears the history and is unmodified".
  - "undo from a changed handler throws a logic error".
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `TextDocument::undo`.
- [ ] **Step 3: Implement** the history as specified (a group stores each edit's final range and removed text; undo applies the inverses with the same last-to-first rule).
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_text_history.cpp,*test_text_document.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_text_history.cpp"` (no `runtime error`).
- [ ] **Step 5: Commit.** `feat(core): TextDocument undo history with merged typing runs, limits and the modified state`

---

### Task 3: TextEdit: the virtual view, segments, painting, caret movement and selection

**Files:**
- Create: `include/widgetbox/text_edit.hpp`, `src/core/text_edit.cpp`, `src/core/text_edit_layout.cpp`, `src/core/text_edit_detail.hpp`, `src/core/text_segment.hpp`, `src/core/text_segment.cpp`, `tests/core/test_text_edit.cpp`, `tests/text/test_text_edit_shaping.cpp`
- Modify: `include/widgetbox/widget.hpp` (Role), `src/core/text_field.cpp` (uses `text_segment.hpp`'s `charClass`; no behaviour change), `src/core/themes_builtin.cpp`, `examples/theme_switcher/themes/widgets.wbtheme`, `tests/core/test_theme_file_examples.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Tasks 1-2; `ScrollArea` (`measureContent`, `placeContent`, `translatesOnScroll`, `userScroll`, `setArrangeOffset`, `autoScroll`, `scrollOffset`), `TextCache::shape`, `FontProvider::caretStops`/`metrics`/`fontsGeneration`, `Painter::glyphRun`/`fillRect`/`pushClip`, `detail::fontFamilyOf`, `Context::addTimer`/`cancelTimer`, `PointerEvent::clicks`, the platform clipboard (`setClipboardText`/`clipboardText`).
- Produces (widget.hpp): `Role` appends `TextEdit` after `PropertyCategory` (comment "The text editor (Layer 2e)").
- Produces (text_segment.hpp, internal): `int charClass(char32_t cp)` (0 blank, 1 word, 2 punctuation: TextField's, moved), `bool canBreakBetween(char32_t before, char32_t after)` (Decisions "Wrapping"; used from Task 5).
- Produces (text_edit_detail.hpp, internal): `class RowMap` (Decisions "Wrapping"; identity until Task 5), `struct Segment { std::size_t begin, end; float x; std::uint32_t row; std::shared_ptr<const GlyphRun> run; std::vector<CaretStop> stops; }`, `struct LineLayout { std::vector<Segment> segments; std::uint32_t rows; float width; }`.
- Produces (text_edit.hpp): `enum class WrapMode { Off, Viewport };` `struct TextEditStats`; `class TextEdit : public ScrollArea` with `static constexpr float kMinContentWidth = 240, kCaretWidth = 1; static constexpr double kCaretBlinkSeconds = 0.53; static constexpr std::size_t kChunkBytes = 2048, kLayoutCacheLines = 1024, kWrapBatchLines = 512;` `TextEdit();` `explicit TextEdit(std::string_view text);` `~TextEdit() override;` `TextEdit& setText(std::string_view)`, `std::string text() const`, `TextDocument& document() const`, `const std::shared_ptr<TextDocument>& sharedDocument() const`, `TextEdit& setDocument(std::shared_ptr<TextDocument>)`, `TextEdit& setReadOnly(bool)`, `bool readOnly() const`, `TextEdit& setPlaceholder(std::string)`, `TextEdit& setHeightInLines(std::size_t minLines, std::size_t maxLines)`, `TextEdit& setWrapMode(WrapMode)` (stored; wrapping itself is Task 5), `WrapMode wrapMode() const`, the selection API of Decisions "TextEdit" (`selections`, `primary`, `caret`, `setSelection`, `setSelections`, `selectedText`, `selectAll`), `void copy()`, `TextPosition positionAt(Vec2) const`, `std::optional<Rect> rectAt(TextPosition) const`, `TextEdit& revealPosition(TextPosition)`, `float lineHeight() const`, `const TextEditStats& stats() const`, `void resetStats()`, `Signal<> selectionChanged` with `onSelectionChanged`, `TextEdit& setScrollOffset(Vec2)` and `setTooltip` re-declared; typeName `"TextEdit"`, `Role::TextEdit`, focusable, IBeam cursor over the text box, `styleParts()` `{"selection", "placeholder", "current-line", "find-match", "find-current"}` (indices fixed; 2e-2 appends).
- Built-in rules (and widgets.wbtheme, triples `{"TextEdit", "", ""}`, `{"TextEdit", "", "selection"}`, `{"TextEdit", "", "placeholder"}`, `{"TextEdit", "", "current-line"}`, `{"TextEdit", "", "find-match"}`, `{"TextEdit", "", "find-current"}`):
  - `TextEdit {background background, foreground text, border border, borderWidth 1, radius radiusSm, padding {itemPadX, controlPadY, itemPadX, controlPadY}, transition}`; `TextEdit:hover {border textMuted}`; `TextEdit:focus {border primary}`; `TextEdit:disabled {foreground textMuted}` (hover before focus, as TextField)
  - `TextEdit::selection {background selection}`; `TextEdit::placeholder {foreground textMuted}`; `TextEdit::current-line {background alpha(text, 0x0F)}`; `TextEdit::find-match {background highlight}`; `TextEdit::find-current {background alpha(warning, 0x66)}`

- [ ] **Step 1: Write the failing tests** (`test_text_edit.cpp`; window 600 x 400, MonoTestFont, a TextEdit filling a Column; helpers to click, drag and press keys as test_text_field.cpp's Fixture):
  - "TextEdit measures three lines and 240 units plus padding" (`setHeightInLines(3, 3)` default: height `3 * 16.8 + 12`; `setHeightInLines(1, 0)` with 5 lines: `5 * 16.8 + 12`; typeName, role, focusable, cursor IBeam).
  - "only the visible rows are laid out" (10 000 lines in a 400-high view: after one frame `stats().linesLaidOut <= 400 / 16.8 + 2`; scrolling by one page lays out at most one page more).
  - "a click puts the caret at the nearest stop of the row" (click at x 8 + 2.6 * 8.4 on row 1: `caret() == {1, 3}`).
  - "dragging selects and auto-scrolls past the edge" (drag from line 0 to below the viewport, a few timer frames: the offset grew and the selection's end follows).
  - "double click selects a word and triple click a line" (`clicks` 2 and 3; the line includes its `'\n'`).
  - "Up and Down keep the sticky x across short lines" (lines `"abcdef"`, `"ab"`, `"abcdef"`: caret at column 5, Down → `{1, 2}`, Down → `{2, 5}`).
  - "Home goes to the first non-blank and then column zero".
  - "PageDown moves by the visible rows minus one and reveals the caret".
  - "Primary+arrows move by words and Shift extends the selection".
  - "copy puts the selection on the clipboard and an empty selection copies its line" (FakePlatform clipboard: `"bc"`; empty selection on line 1: `"line one\n"`).
  - "control characters keep their bytes and draw nothing" (text `"a\x01b"`: `text()` keeps the byte; the stops step over it).
  - "rectAt answers visible positions and nullopt for scrolled-out rows".
  - "the placeholder shows while the document is empty".
  - "the caret blinks while focused and the timer stops on blur and destruction" (TextField's blink checks).
  - "setDocument during a selection drag ends the drag" (no crash under ASan; the next Move selects nothing).
  - "a shared document shows the same text in two views".
  - "the theme parts colour the selection and the current line" (RecordingRenderer: the selection rect has `alpha(primary, 0x66)`).
- [ ] **Step 2: Write the real-font tests** (`tests/text/test_text_edit_shaping.cpp`, FontSystem with the embedded Inter, as `tests/text/test_caret.cpp`):
  - "the caret never stops inside a cluster with real shaping" (`"éx"`: Right from 0 goes to 3; a ZWJ family emoji is one step).
  - "Left and Right move logically through a right-to-left run" (Hebrew letters: Right increases the byte column each press; the caret's x is the stop's).
- [ ] **Step 3: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `widgetbox/text_edit.hpp`.
- [ ] **Step 4: Implement** the view as specified (Decisions "TextEdit", "Line layout"): `measureContent` and `placeContent` read only cached layouts and the RowMap (no provider call for lines not yet laid out in `measureContent`: their width is not known yet, per "content size"), layouts of the visible rows are made in `placeContent` (the provider is not user code), painting reads them; the `charClass` move keeps every TextField test passing.
- [ ] **Step 5: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_text_edit.cpp,*test_text_field.cpp,*test_theme_file_examples.cpp,*test_hostile_macros.cpp"`, the whole suite; `cmake --build build-clang` (exit 0), `build-clang/tests/widgetbox_text_tests -sf="*test_text_edit_shaping.cpp"`; `build-text-asan/tests/widgetbox_core_tests -sf="*test_text_edit.cpp"` (no `runtime error`).
- [ ] **Step 6: Commit.** `feat(core): TextEdit view: virtual rows over segments, caret movement, selection and copy`

---

### Task 4: Editing: typing, deletion, indentation, clipboard, undo keys, IME, read-only and logs

**Files:**
- Create: `tests/core/test_text_edit_editing.cpp`
- Modify: `include/widgetbox/text_edit.hpp`, `src/core/text_edit.cpp`, `tests/text/test_text_edit_shaping.cpp`

**Interfaces:**
- Consumes: Tasks 1-3; `TextInputEvent`, `TextEditingEvent`, `PlatformBackend::clearComposition`/`setTextInput`, `Widget::textInputArea`.
- Produces (TextEdit): `void cut()`, `void paste()`, `void undo()`, `void redo()`, `TextEdit& setIndentUsingSpaces(bool on, int width = 4)`, `bool indentUsingSpaces() const`, `int indentWidth() const`, `TextEdit& setTabMovesFocus(bool)`, `TextEdit& appendText(std::string_view)`, `TextEdit& setLineLimit(std::size_t)`, `bool composing() const`, `std::optional<TextInputArea> textInputArea() const override`, `bool acceptsTextInput() const override` (enabled and not read-only), `Signal<> edited` with `onEdited`; keys, IME and read-only per Decisions "TextEdit".

- [ ] **Step 1: Write the failing tests** (`test_text_edit_editing.cpp`):
  - "typing inserts at the caret and emits edited once per event".
  - "Enter is its own undo step" (type `"ab"`, Enter, type `"cd"`; undo → `"ab\n"`; undo → `"ab"`; undo → `""`).
  - "Enter inserts a line break and keeps the caret visible at the last line" (a 3-line view scrolled to the end: after Enter the caret's row is inside the viewport).
  - "Backspace and Delete remove a stop, a selection or a word".
  - "Tab inserts the indent unit and indents selected lines" (`'\t'` by default; `setIndentUsingSpaces(true, 2)`: two spaces; a two-line selection: both lines indented, selection kept over them; Shift+Tab removes them).
  - "Primary+Tab and Escape bubble" (the window's focus moves on Primary+Tab).
  - "setTabMovesFocus leaves Tab to the window".
  - "cut and paste go through the clipboard as one undo step each".
  - "a typing run is one undo step and a caret move ends it" (type "abc", undo: empty; type "ab", Left, "c", undo: `"ab"` with caret restored).
  - "Primary+Y and Primary+Shift+Z redo".
  - "an IME composition draws inline and its commit is its own undo step" (preedit `"ni"` not in `text()`; commit `"你"`; undo removes only it; `textInputArea()` at the caret).
  - "a programmatic edit during composition ends the composition" (`clearComposition` called once; preedit gone; caret mapped).
  - "read-only refuses edits and still copies and moves" (typing, Backspace, paste, Tab: no change and keys not consumed except movement; `acceptsTextInput()` false).
  - "appendText follows the tail only when scrolled to the bottom" (at the bottom: stays at the bottom; scrolled up: offset unchanged).
  - "setLineLimit drops the oldest lines in the same append" (limit 100, append 150 lines: `lineCount() == 100`, the last line is the last appended, history empty).
  - "an edit by another view maps the caret before an insertion at the caret" (shared document; the other view inserts at this view's caret: this caret stays before the text).
  - Added to `tests/text/test_text_edit_shaping.cpp`: "Backspace removes a whole cluster with real shaping" (`"é"`: one Backspace at the end leaves `""`).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `TextEdit::cut`.
- [ ] **Step 3: Implement** as specified: every user edit goes through `TextDocument::applyEdits` with `selectionsBefore`/`selectionsAfter`, merge `Typing` for typed text and `Deleting` for Backspace/Delete runs; `breakUndoMerge()` on caret moves, clicks, focus changes and composition start.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_text_edit_editing.cpp,*test_text_edit.cpp,*test_ime.cpp"`, the whole suite; `build-clang/tests/widgetbox_text_tests -sf="*test_text_edit_shaping.cpp"`; `build-text-asan/tests/widgetbox_core_tests -sf="*test_text_edit_editing.cpp"` (no `runtime error`).
- [ ] **Step 5: Commit.** `feat(core): TextEdit editing: typing, indentation, clipboard, undo keys, IME, read-only mode and log appends`

---

### Task 5: Soft wrapping, the RowMap and scroll anchoring

**Files:**
- Create: `tests/core/test_text_wrap.cpp`
- Modify: `src/core/text_edit_layout.cpp`, `src/core/text_edit_detail.hpp`, `src/core/text_segment.cpp`, `src/core/text_edit.cpp`, `include/widgetbox/text_edit.hpp` (documentation)

**Interfaces:**
- Consumes: Tasks 3-4 (`RowMap`, segments, `canBreakBetween`), `Context::addTimer` (0 delay), `ScrollArea::setArrangeOffset`.
- Produces: `WrapMode::Viewport` behaviour, the RowMap's estimates and refinement, scroll anchoring, row-wise Up/Down/Home/End/PageUp/PageDown, per Decisions "Wrapping". Task 5 owns `canBreakBetween`'s body; `RowMap::setRows(line, 0)` (a hidden line) is supported and tested here for 2e-2's folding.

- [ ] **Step 1: Write the failing tests** (`test_text_wrap.cpp`; a TextEdit whose text box is 84 units wide (10 MonoTestFont cells)):
  - "canBreakBetween follows the tailored line-break rules" (space then letter: true; letter then letter: false; `'-'` then `'b'`: true; `'a'` then `')'`: false; `'('` then `'a'`: false; U+4E00 then U+4E01: true; U+4E00 then U+3002: false).
  - "a long line wraps at spaces and hangs the trailing space" (`"aaaa bbbb cccc"` → rows `"aaaa "`, `"bbbb "`, `"cccc"`; `lineCount() == 1`, the content height 3 rows).
  - "a word wider than the row breaks at the last stop that fits" (`"abcdefghijklmnop"` → 10 + 6).
  - "a one-unit viewport gives one caret stop per row" (every row holds one stop; no row is empty).
  - "Up and Down move by visual rows inside a wrapped line" and "Home and End go to the row's ends".
  - "RowMap maps rows to lines with hidden lines skipped" (unit test of the internal class: rows {1, 3, 0, 2}: `totalRows() == 6`, `lineAtRow(4) == {3, 0}`, `firstRow(3) == 4`; `insertLines` and `eraseLines` keep it consistent).
  - "estimates refine in batches until exact" (5000 long lines, a width change: after the first frame at most `kWrapBatchLines` plus the visible lines measured (`stats().wrapLinesMeasured`); after enough `update()`s none is estimated and `totalRows()` equals the exact count).
  - "refining estimates above the view does not move it" (scrolled to line 3000: the first visible line and its y are the same before and after refinement).
  - "changing the width keeps the first visible line".
  - "Enter at the last line keeps the caret visible" (wrapped mode).
  - "turning wrapping on keeps the selection".
  - "with wrapping off the content widens as longer lines are seen".
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); the wrap cases fail (one row per line).
- [ ] **Step 3: Implement** as specified: rows from each chunk's stops with `canBreakBetween`; the refinement timer runs while estimates remain and is cancelled with the widget; anchoring runs in `placeContent` through `setArrangeOffset` semantics (no user code).
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_text_wrap.cpp,*test_text_edit.cpp,*test_text_edit_editing.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_text_wrap.cpp"` (no `runtime error`).
- [ ] **Step 5: Commit.** `feat(core): TextEdit soft wrapping with tailored line breaks, incremental row counts and scroll anchoring`

---

### Task 6: Multiple cursors and column selection

**Files:**
- Create: `tests/core/test_text_multicursor.cpp`
- Modify: `src/core/text_edit.cpp`, `include/widgetbox/text_edit.hpp` (documentation)

**Interfaces:**
- Consumes: Tasks 3-5.
- Produces: the gestures, keys and edit rules of Decisions "Multiple cursors" on the existing selection API; `TextEdit& addNextOccurrence()` (Primary+D's action, public for menus).

- [ ] **Step 1: Write the failing tests** (`test_text_multicursor.cpp`):
  - "Alt+click adds a caret and typing inserts at both" (`"ab\ncd"`: carets at {0, 1} and {1, 1}; type `"x"`: `"axb\ncxd"`).
  - "typing at five carets is one undo step that restores the five carets".
  - "Backspace at carets that meet merges them" (carets at {0, 1} and {0, 2} in `"abc"`: Backspace twice → one caret at {0, 0}).
  - "Alt+Shift+drag makes one selection per row by x" (three lines, the middle one short: the middle row gets a caret at its end).
  - "Shift+Alt+Down adds a caret on the next row at the sticky x".
  - "Primary+D selects the word and then adds the next occurrence" (`"foo bar foo foo"`: three presses select three `"foo"`; whole-word: `"food"` is skipped).
  - "Escape keeps only the primary selection" (consumed; a second Escape bubbles).
  - "paste distributes clipboard lines across as many carets".
  - "copy joins the selections with line breaks".
  - "an edit in another view sharing the document maps this view's carets".
  - "selections never overlap after setSelections" (overlapping input merged; the primary follows its selection).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); the multi-cursor cases fail.
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_text_multicursor.cpp,*test_text_edit_editing.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_text_multicursor.cpp"` (no `runtime error`).
- [ ] **Step 5: Commit.** `feat(core): TextEdit multiple cursors, column selection and add-next-occurrence`

---

### Task 7: Search: literal, whole-word and linear-time regular expressions

**Files:**
- Create: `include/widgetbox/text_search.hpp`, `src/core/text_search.cpp`, `tests/core/test_text_search.cpp`
- Modify: `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Task 1 (`TextDocument::lineText`, positions), `text_segment.hpp`'s `charClass`, `detail::decodeUtf8`.
- Produces (text_search.hpp): everything in Decisions "Search": `struct SearchOptions`, `struct LineMatch`, `class SearchPattern` (with `static constexpr std::size_t kMaxProgram = 4000, kMaxRepeat = 1000, kMaxNesting = 100;`), `struct SearchResult`, `inline constexpr std::size_t kMaxMatches = 20000; inline constexpr std::uint64_t kStepBudget = 20000000;` `SearchResult findAll(...)`, `std::optional<TextRange> findNext(...)`.

- [ ] **Step 1: Write the failing tests** (`test_text_search.cpp`):
  - "literal search is case-insensitive by ASCII folding unless asked" (`"Foo"` finds `"FOO"`; with `caseSensitive` it does not; `"É"` does not find `"é"`).
  - "whole word matches only at word boundaries" (`"foo"` in `"foo food _foo foo."`: offsets 0 and 14).
  - "regex classes, anchors, groups and alternation" (`^\s*(\w+)\s*=` on `"  name = 1"` → group 1 `"name"`; `a|bc` leftmost-first; `[^0-9]+` ; `\bfoo\b`; `.` matches one multi-byte code point; `\x41` and `\u{1F600}`).
  - "lazy and counted repeats" (`a+?` on `"aaa"` → `"a"`; `a{2,3}` → `"aaa"`; `(ab){2}`).
  - "expand inserts groups and dollars" (`(\w+)@(\w+)` with `"$2 at $1 $$ $&"`).
  - "empty matches are skipped" (`^`, `$` and `a*` on `"bbb"` find nothing; `a*` on `"baa"` finds `"aa"` at 1).
  - "invalid patterns report where" (`"(ab"` → error starts with "Unbalanced parenthesis"; `"[ab"` "Unterminated character class"; `"*a"` "Nothing to repeat at 0"; `"a\\"` "Trailing backslash"; `"\\q"` "Invalid escape"; `valid()` false and `find` answers nullopt).
  - "deep nesting and huge repeats are refused with a message" (1000 nested groups: "Pattern nested too deeply"; `a{1001}`: "Repeat count too large"; `a{1000}{1000}`: "Pattern too complex").
  - "a catastrophic pattern runs in linear steps" (`(a*)*b` on 10 000 `'a'`: no match, `steps <= 10001 * kMaxProgram`; the same for `(a|a)*b`).
  - "findAll walks lines in order and stops at the limit or the budget" (10 000 lines with 3 matches each and `limit` 100: 100 matches, `complete` false; a step budget run reports `complete` false).
  - "findNext wraps around in both directions".
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `widgetbox/text_search.hpp`.
- [ ] **Step 3: Implement** the literal searcher, the recursive-descent parser bounded by `kMaxNesting` (the only recursion, over the pattern, never the input), the compiler to a Pike VM program and the VM (thread list with capture slots; a step is one thread advanced over one code point).
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_text_search.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_text_search.cpp"` (no `runtime error`).
- [ ] **Step 5: Commit.** `feat(core): text search with literal, whole-word and Pike-VM regular expressions`

---

### Task 8: The find and replace bar

**Files:**
- Create: `src/core/text_find_bar.cpp`, `tests/core/test_text_find_bar.cpp`
- Modify: `include/widgetbox/text_edit.hpp`, `src/core/text_edit.cpp`, `src/core/text_edit_layout.cpp` (match painting, placing the bar in `placeContent`), `src/core/themes_builtin.cpp`, `examples/theme_switcher/themes/widgets.wbtheme`, `tests/core/test_theme_file_examples.cpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Tasks 3-7; `TextField` (`onChange`, `onSubmit`, `setPlaceholder`), `Button`, `Label` (`setTag`), `Row`, `Widget::setCheckedState`.
- Produces (text_edit.hpp): `class TextFindBar : public Widget` (built only by its TextEdit, a Passkey as ViewItem's): `TextField& findField()`, `TextField& replaceField()`, `bool replaceShown() const`, `Label& status()`; typeName `"TextFindBar"`; and on TextEdit the find API of Decisions "Find and replace" (`openFind`, `closeFind`, `findOpen`, `findBar`, `setSearch`, `searchMatches`, `currentMatch`, `findNext`, `findPrevious`, `replaceCurrent`, `replaceAll`, `static constexpr float kFindBarWidth = 360, kFindBarMargin = 8;`).
- Built-in rules (and widgets.wbtheme, triples `{"TextFindBar", "", ""}`, `{"FindToggle", "", ""}`, `{"Label", "find-error", ""}`):
  - `TextFindBar {background surfaceRaised, border border, borderWidth 1, radius radiusSm, padding {4, 4, 4, 4}, shadow elevation1}`
  - `FindToggle {background transparent, foreground textMuted, radius radiusSm, padding {4, 2, 4, 2}}`; `FindToggle:hover {backgroundMix hoverMix}`; `FindToggle:checked {background highlight, foreground text}`
  - `Label.find-error {foreground danger}`

- [ ] **Step 1: Write the failing tests** (`test_text_find_bar.cpp`):
  - "Primary+F opens the bar with the selected text and focuses the find field".
  - "typing in the find field highlights every match and shows the count" (`"3 of 3"` after Enter; `searchMatches().size() == 3`; RecordingRenderer has three `find-match` rects in view).
  - "Enter and Shift+Enter cycle through matches and wrap".
  - "the toggles change the options and Alt+C toggles case".
  - "an invalid pattern shows its message and no matches" (regex on, `"(a"`: the status Label tagged `find-error` starts with "Unbalanced parenthesis").
  - "Replace replaces the current match and moves on".
  - "Replace All is one undo step" (10 000 matches over 10 000 lines: one `edited`, one undo restores the text and selections).
  - "regex Replace All expands groups".
  - "an edit while the find bar is open re-searches only the changed lines" (10 000 lines: after typing on line 5000, `stats().linesSearched` grew by 1; matches after it shifted).
  - "read-only hides the replace row and Primary+H opens find only".
  - "Escape closes the bar and returns focus to the TextEdit".
  - "the bar stays at the viewport's top-right while scrolling".
  - "results past the limit show a plus" (`"20000+ results"`).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `TextEdit::openFind`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_text_find_bar.cpp,*test_text_search.cpp,*test_theme_file_examples.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_text_find_bar.cpp"` (no `runtime error`).
- [ ] **Step 5: Commit.** `feat(core): TextEdit find and replace bar with match highlights and incremental re-search`

---

### Task 9: Large files and the 10k-line typing budget

**Files:**
- Create: `tests/core/test_text_edit_perf.cpp`
- Modify: `src/core/text_edit_layout.cpp`, `src/core/text_edit.cpp`, `src/core/text_document.cpp` (only where a test shows unbounded work)

**Interfaces:**
- Consumes: Tasks 1-8; a counting `FontProvider` in the test (wraps MonoTestFont, counts `shape`, `measure` and `caretStops`).
- Produces: no new API. The bounds below are the design's "within a frame budget" made countable (2a-1's ruling: counted, not timed).

- [ ] **Step 1: Write the failing or passing tests** (`test_text_edit_perf.cpp`; documents of 10 000 and 100 000 lines of 40-80 ASCII characters from a seeded generator; a 600 x 800 window, about 47 visible rows):
  - "typing in a 10k-line file costs only the visible rows" (100 keystrokes in the middle, one `update()` each: per keystroke at most 1 line laid out, at most 2 provider calls beyond TextCache hits, `linesSearched == 0`, `pieceCount()` unchanged after the first).
  - "the same typing costs the same at 100k lines" (identical per-keystroke counts).
  - "Enter in a 10k-line wrapped file measures no line outside the view" (`wrapLinesMeasured` grows by at most the visible rows per Enter after refinement finished).
  - "scrolling a 10k-line file lays out at most the newly visible rows".
  - "a one-megabyte line is laid out in segments and typing at its end re-lays one" (one line of 1 048 576 `'a'` with a space every 60 bytes: the first layout shapes the visible segments only; a keystroke at the end shapes at most 2 segments).
  - "the find bar on a 10k-line file searches each line once per pattern change".
  - "opening a 10 MB document indexes it once and paints the first screen" (`setText` of 10 MB: one `reset`; the first frame lays out only visible rows).
- [ ] **Step 2: Run them.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_text_edit_perf.cpp"`. Any failure names unbounded work.
- [ ] **Step 3: Fix** each unbounded path the tests found, without changing any API.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_text_edit_perf.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_text_edit_perf.cpp"` (no `runtime error`).
- [ ] **Step 5: Commit.** `test(core): counted budgets for typing, scrolling and searching in 10k- and 100k-line files`

---

### Task 10: TextEdit in the editor shell, theme switcher and mobile smoke; docs, dispositions, CI

**Files:**
- Create: `docs/guides/text-edit.md`
- Modify: `examples/editor_shell/main.cpp`, `examples/theme_switcher/main.cpp`, `tests/mobile/smoke_app.cpp`, `README.md`, `docs/guides/theming.md`, `docs/superpowers/notes/2026-10-21-layer1a-followups.md`

**Interfaces:**
- Consumes: everything above; no new library API (a missing one is a gap in an earlier task: fix it there).
- The editor shell: Console becomes a read-only `TextEdit` (`appendText` of the shell's log lines, `setLineLimit(10000)`, `WrapMode::Viewport`); a new "Notes" panel tabbed with Scene holds an editable `TextEdit` (wrapped, find bar). The smoke run (`WIDGETBOX_APP_SMOKE_ITERATIONS=3`) adds queued real input, in order: click into Notes; type `"hello"`, Enter, type `"world"`, Primary+Z (the text is `"hello\n"`: the typing run after Enter is one step); type `"world"` again; Alt+click a second caret and type `"!"` (two `"!"`); Primary+F, type `"world"`, Enter (the primary selection is `"world"`), Escape (focus back in Notes); click into Console, Primary+End, Primary+C with an empty selection (the clipboard holds the last log line and its line break).
- The theme switcher shows a TextEdit with a few lines and a find bar open, so the theme files style them.
- Mobile smoke: the app gains a `TextEdit` beside its DockSpace, built and painted on the device, logging `textedit-ready` (no input injected).

- [ ] **Step 1: Extend the example and its smoke checks.** `cmake --build build-clang` (exit 0); `ctest --test-dir build-clang -R example_editor_shell` fails until they pass.
- [ ] **Step 2: Implement** them, the theme switcher's and the mobile smoke's TextEdits.
- [ ] **Step 3: Update the docs and the notes.** README: TextEdit and TextDocument in the Layer 2 widget list, release notes (`Role::TextEdit`; `text_segment.hpp` takes TextField's word classes with no behaviour change). `docs/guides/text-edit.md`: the document model (positions are byte columns, LF lines, line endings, normalisation, the piece tree's costs, sharing a document), the undo history and merging, keys and gestures (the multi-cursor and column gestures, Primary+Tab as the way out), read-only and logs (`appendText`, `setLineLimit`), wrapping and its break rules, search syntax and its limits, the find bar's keys, the statistics. theming.md's parts table: TextEdit (`selection`, `placeholder`, `current-line`, `find-match`, `find-current`), TextFindBar, FindToggle (`:checked`), `Label.find-error`. Notes: add a "From Layer 2e-1" section (Done list, rulings in force, the out-of-scope list), and update in place the dispositions rows "Multi-line editing", "Full Unicode bidi UAX #9 and line breaking UAX #14" and "Full UAX #29 graphemes" with this plan's Disposition table's text.
- [ ] **Step 4: Verify.** `grep -nE '(->|\.)(measure|arrange)\(' src/core/text_*.cpp`: only the cached forms; `grep -n "std::regex\|<regex>" src include`: nothing. Then, each after its `cmake --build` exits 0: `ctest --test-dir build --output-on-failure`, `ctest --test-dir build-clang`, `ctest --test-dir build-text-asan 2>&1 | grep -c "runtime error"` (0) and the run passes, `ctest --test-dir build-asan-sdl3`, `cmake -DJOB=default -P tools/ci/run.cmake`, `cmake -DJOB=tsan -P tools/ci/run.cmake`, `cmake -DJOB=android -P tools/ci/run.cmake` (the mobile smoke logs `textedit-ready`; the only device step).
- [ ] **Step 5: Commit.** `feat(examples): TextEdit console and notes in the editor shell; docs and dispositions for Layer 2e-1`

---

## Disposition (2e scope and notes items; shared by 2e-1 and 2e-2)

| Item | Where |
|---|---|
| Text storage that scales: a piece table (design §6 "2e") | 2e-1 Task 1 (`TextDocument`: a piece tree with per-buffer line starts) |
| Multi-cursor editing (design §6 "2e") | 2e-1 Task 6 |
| Undo and redo; TextEdit keeps its own undo stack (design §6 "2e", "Undo") | 2e-1 Tasks 2, 4 (`TextDocument`'s history, shared by views of one document; `UndoStack` is not involved) |
| Find and replace (design §6 "2e") | 2e-1 Tasks 7, 8; regular expressions decided yes, through a linear-time Pike VM (no `std::regex`) |
| Read-only mode; logs, consoles, notes and descriptions (design §2 goal 4) | 2e-1 Tasks 3, 4 (`setReadOnly`, `appendText`, `setLineLimit`), Task 10 (the shell's Console and Notes) |
| Typing in a 10k-line file within a frame budget (design §4, §8) | 2e-1 Task 9 (counted, 2a-1's ruling); with highlighting-like hooks on, 2e-2 Task 8 |
| The six extension hooks: styled ranges, decorations, gutters, folding, anchored pop-ups, input plug-ins (design §2 goal 4, §6 "2e") | 2e-2 Tasks 1-6 |
| Multi-line editing (notes, 1e-1 out of scope, "Layer 2") | 2e-1 Tasks 3-6 (`TextEdit`) |
| Full Unicode bidi UAX #9 (notes, deferred from 1b, "2e: TextEdit wrapping and caret movement need them") | Not in 2e, stays open (text module): TextEdit moves the caret in logical order and takes every x from `FontProvider::caretStops`, as TextField does, so pure right-to-left lines and FontSystem's script runs work; neutrals and digits inside an RTL run still reverse. A real UAX #9 needs the bidi class tables and a run splitter inside `FontSystem::shapeLine`, which TextEdit would inherit unchanged; it is the text module's work, not the editor's |
| UAX #14 line breaking (notes, deferred from 1b) | 2e-1 Task 5 delivers the tailored subset TextEdit's wrapping needs (spaces, hyphens, CJK, no break before closing or after opening punctuation, emergency breaks at caret stops). Full UAX #14 (every class, for `TextOptions::wrap` in Labels) stays open: it needs LineBreak.txt's tables |
| Full UAX #29 graphemes (notes, 1e-1 Decisions) | Partly: TextEdit's movement, deletion and selection snap to `caretStops`, which apply FontSystem's existing subset, and Backspace removes a whole cluster (2e-1 Tasks 3, 4). The rules that need tables (Prepend, SpacingMark, Indic conjunct breaks) stay open with the text module |
| A multi-line string editor for the property grid (notes, From Layer 2d-2; the `setEditor` hook) | 2e-2 Task 7 (the built-in `"text"` editor key) |
| `Popup::openNear` as the hook for caret-anchored pop-ups (notes, From Layer 2d-1) | 2e-2 Task 5 (`TextEdit::openPopupAt`, which places through `openNear` and re-places after scrolls and edits) |
| Configurable tab width | Stays open (text module): `FontProvider` fixes tab stops at four space advances and `caretStops` takes no options; TextEdit's indent unit is configurable |
| Apple-native text keys (Option+arrows, Cmd+arrows) | Stays open, for TextField and TextEdit together |
| Overwrite mode, visible whitespace, minimap, line move/duplicate/comment, snippets | Not in 2e: 2f plug-ins or host commands through 2e-2's hooks |

---

## Revision log

Preflight rulings and final-review fixes are recorded here as they are applied, in the 2b-2d plans' form ("P1: what changed (where)").

Controller rulings on the planner's open decisions (2026-10-26), binding on 2e-1 and 2e-2; the preflight checks the tasks against them:

- C1: hosts push spans, decorations, markers and folds; TextDocument's `adjusting` signal moves them with the text before `changed`. No host code runs in layout or paint. Accepted as planned.
- C2: core's own linear-time regex engine (one line per match, ASCII case folding) instead of `std::regex` (recursive, slow, locale-bound). Accepted; the guide states the limits.
- C3: an `appendText` at the document's end keeps the undo history (no recorded entry; earlier offsets are unchanged). Only edits that shift recorded offsets without being recorded (the line limit trimming the start, a host `setText`) clear it. Task 2 or 4 tests that an append in an editable document leaves undo working.
- C4: the tab width is a TextEdit property (`setTabWidth`, default 4, 1 to 16); TextEdit lays tabs out itself by splitting pieces at tabs, so it does not need `FontProvider` to know a tab size. Kerning restarting at pieces of at most 2048 bytes and at wrapped rows is accepted.
- C5: UAX #9 bidi and the table-driven parts of UAX #29 and UAX #14 stay open, owned by the text module (`FontSystem`), not the editor. TextEdit takes every x from `caretStops` and moves in logical order so it inherits them unchanged. Task 10 records them in the notes as open with this reason, and the README names them as known gaps.

Preflight rulings P1-P24 (`.superpowers/sdd/2026-10-26-layer2e-text-edit/preflight.md`, accepted as written on 2026-10-26; each binds the tasks it names). Plan-breaking ones resolved:

- P1 (C3): an unrecorded edit that only inserts at the document's end keeps undo/redo (breaks the merge, makes the unmodified mark unreachable); any other unrecorded edit, including appendText with line-limit trimming, clears (Task 2).
- P2 (C4): `setTabWidth(int)` [1, 16] default 4; chunks are cut at tabs, which TextEdit lays out itself from the space advance (Task 3).
- P5: wrap measurement and first-visible-line anchoring run in `TextEdit::arrange` before `ScrollArea::arrange`, as ItemView does (Tasks 3, 5).
- P8: line layouts are per chunk with lazily shaped runs; unchanged chunks keep their layout after an edit; the 1 MB-line test names its wrap mode and counts (Tasks 3, 9).
- P10: TextDocument gains `beginUndoGroup`/`endUndoGroup` and `setUndoSelectionsAfter` for 2e-2's input plug-ins (Task 2).
- Others: P3 README known gaps (T10); P4 styleParts order and thumb rules (T3); P6 padding in the scrolled content; P7 runs follow atlasGeneration; P9 wrapped-row caret affinity; P11 one paint order for 2e-1 and 2e-2; P12 throwing handlers and modifiedChanged last; P13 T1/T2 declarations; P14 Primary as TextField; P15 onAdjusting; P16 internal FindField; P17 find bar layout and Replace All limits; P18 Escape order; P19 Files; P20 test precision; P21 Review Focus tests; P22 pimpl headers; P23 mobile smoke marker; P24 shell smoke and greps.

Task 7 review rulings (2026-10-26):

- S1: an empty match is never reported; the engine returns the leftmost non-empty match (PCRE2's NOTEMPTY), so `a*?` on "aaa" finds "a". This replaces Decisions' "moves on by one code point" wording; Replace All never inserts at every position.
- S2: `findNext` stops at the step budget too (returns nothing), and `findAll`/`findNext` take an optional step budget (default `kStepBudget`) so the find bar can search in slices across frames.
- S3: whole word means neither edge of the match lies inside a word (the character before the start and the character after the end are not both word characters with the match's edge characters), so needles that begin or end with punctuation behave as users expect.

Final review (2026-10-27), one fix wave (5c08f29): capped-log appends cost O(appended) through a GapVector head offset; `EditMerge::Join`; the `edited` rule documented; fluent history setters, `SearchPattern::kMaxMatches`/`kStepBudget`, private `Compiled`/`Resume`; the find bar carries a line's hash across slices within the budget; `-Wshadow-uncaptured-local` on Clang (so desktop builds catch what NDK clang reports); touch selection recorded for Layer 4. R1 and R2 carried into the 2e-2 plan.
