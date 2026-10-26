# WidgetBox Layer 2d-1: Editing Widgets and File Dialogs (number fields, combo box, colour picker, file system, file dialogs) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The editing widgets an inspector and a desktop tool need, each usable on its own: Unity-style numeric drag fields (`NumberField`, scrubbed by dragging the field or a `DragLabel`), an editable `ComboBox`, a `ColorPicker` and `ColorButton` (HSV, alpha, hex, HDR), the form additions the notes parked for 2d (password fields, an indeterminate Checkbox and ProgressBar, a vertical Slider), movable and resizable dialogs, and file open, save and folder dialogs drawn by WidgetBox over a `FileSystem` adapter (a desktop implementation in the SDL3 module, an in-memory one in core, and a hook for a system picker). The 2d items of the follow-up notes come first: a per-position `tooltipAt` hook (with `Popup::openNear`, which 2e's caret pop-ups will reuse) and a `TreeModel` membership query. The property grid and inspector adapters follow in **2d-2** (`2026-10-25-layer2d2-property-grid.md`), built from these widgets.

**Architecture:**
- **Fields over TextField.** `NumberField` and `ComboBox` derive from `TextField` (editing, IME, undo, clipboard come for free) through one new protected hook, `TextField::reservedInsets()`, which keeps room inside the padding for a prefix or an arrow. Numbers are parsed, evaluated and formatted locale-free with integer arithmetic (`number_detail.hpp`), never `from_chars`/`to_chars` for floating point.
- **Edit sessions.** Every value widget reports a gesture as `editBegun`, any number of value signals, then `editEnded(bool committed)`: a scrub, a typing session or a colour drag is one session, so 2d-2's inspector makes one undo entry of it. Escape cancels a session and restores the value.
- **Reuse.** The ComboBox list is a `ListView` in a `Popup`; the colour picker is built from `NumberField`s, `DragLabel`s and a `TextField`; the file dialog is a `Dialog` holding a `ListView` of places, a sortable `TableView`, a `ComboBox` for the name and a `Dropdown` of filters, all over the `FileSystem` interface, whose listing may answer later (on the UI thread), so a host's slow or virtual file system never blocks the dialog's code path.

**Tech Stack:** C++26 mode (common subset), CMake 4.4, Ninja, doctest 2.4.12, SDL 3.4.18. Compilers: GCC 16.2, Clang 23, NDK r30.

**Spec:** `docs/superpowers/specs/2026-10-24-layer2-editor-kit-design.md` (§2 goal 3 "an inspector that grows" (2d-2), goal 6 "numeric drag fields (Unity-style drag on the label)", "colour picker", "an editable ComboBox (deferred from Layer 1)", "file open/save dialogs drawn by WidgetBox", "dragging an asset onto an inspector field" (2d-2); §4 "looks dated", "breaks Layer 1 guarantees"; §5 iOS 15 bans, backend-agnostic core ("file system listing … behind an interface, with an implementation in the SDL3 backend module"), SDL3's `SDL_EnumerateDirectory`/`SDL_GetPathInfo`; §6 "2d", "File dialogs", "File dialogs on phones"; §7 "the editable ComboBox", "Windows path-confinement refinements"; §8), under `docs/superpowers/specs/2026-10-21-widgetbox-design.md` (§6.4 lifetime and `onX` callbacks, §6.7 theming, §7 Layer 2 "color picker, numeric drag fields, file dialogs (WidgetBox-drawn)", Android and iOS must run). Scope inputs: every item marked 2d in `docs/superpowers/notes/2026-10-21-layer1a-followups.md` (disposition table at the end, shared with 2d-2). **Depends on** 2a-2c, merged on `main` (8e86bad); their Decisions and Global Constraints apply unchanged. Interfaces below are written against the merged headers (`widget.hpp`, `context.hpp`, `popup.hpp`, `dialog.hpp`, `widgets.hpp`, `text_field.hpp`, `item_model.hpp`, `item_view.hpp`, `list_view.hpp`, `tree_view.hpp`, `table_view.hpp`, `tab_bar.hpp`, `painter.hpp`, `color.hpp`, `theme_file.hpp`, `drag_drop.hpp`, `sdl3.hpp`, `app.hpp`).

## Global Constraints

- Everything in 2c-2's Global Constraints, verbatim: the C++26 subset and the iOS 15 bans (no `std::filesystem`, `std::format`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `expected`), MIT and no new dependency, no OS calls in core (only `src/sdl3/` touches SDL), ASCII public headers (`\u` escapes in `.cpp`), `-Werror`, single-threaded UI with safe removal from any handler, doctest with no `;` in test names (ctest splits names on it and configure rejects them), layout units, counted (not timed) performance tests.
- **No enumerator named `None`** (X11 macro; `tests/core/test_hostile_macros.cpp`): this plan uses `ComboFilter::ShowAll`, `FileKind::Other`, `PathStyle::Posix`, `FileDialogMode::Open`.
- **Android:** only through `cmake -DJOB=android -P tools/ci/run.cmake` or `tools/mobile/android_smoke.sh` (port 5580). Never a bare `adb`; never emulator-5554, emulator-5556 or device 3B15AB00E3K00000. Never push.
- **Backend compatibility** (2c-2, verbatim): every new `PlatformBackend` member has a default (capabilities all false, calls doing nothing and answering `nullopt`/false/empty), so custom and embedded backends compile and behave as in 2c-1. A throwing capability call is treated as unsupported (false or `nullopt`), never propagated out of a drag or the dock; so is a throwing `Context::createWindow` for a torn-off or Preview window (the dock floats a frame instead, the session shows no OS preview). Window positions are known exactly when `windowOrigin` answers (the 2b-2 contract), never from `capabilities().windowPositions` alone, so a 2b-2 backend that implements `windowOrigin` without `capabilities()` keeps its cross-window drags. (2d-1 adds no `PlatformBackend` member.)
- **SDL tests and smoke runs** (2c-2, verbatim) use `SDL_VIDEODRIVER=offscreen` (as every existing SDL test); nothing in this plan opens a window on the user's desktop. Offscreen ignores `SDL_SetWindowPosition` on a shown window and re-centres a window placed while hidden when it is shown (tests/sdl3/test_platform.cpp): position tests use hidden windows or windows created shown, and the smoke reads positions back with `windowOrigin`. The Wayland path is tested with a FakePlatform that reports no positions; the real Wayland session check is a manual checklist the user runs (Task 7), never run by an implementer. (In 2d-1: tests/sdl3/test_file_system.cpp, the `App::fileSystem` test and the editor-shell smoke run offscreen; 2d-1 has no Wayland checklist.)
- **Theme rules:** each task that adds built-in rules adds them in the same task to `src/core/themes_builtin.cpp` (`addRules`), `examples/theme_switcher/themes/widgets.wbtheme` (same order, tokens as `$name`) and `kBuiltinTriples` in `tests/core/test_theme_file_examples.cpp`. Rules are written below in the 2c plans' shorthand; `highlight` is `alpha(primary, 0x33)` and `hoverMix`/`pressMix` are addRules' locals. A subclass with its own typeName gets no rule of its base type: `NumberField` and `ComboBox` repeat TextField's six rules (base, `:hover`, `:focus`, `:disabled`, `::selection`, `::placeholder`; three triples per type) through one loop over the three types in addRules; widgets.wbtheme, which has no loop, writes each type's six rules out in the same order, after TextField's.
- **Layout rule:** new containers use `measureCached`/`arrangeCached`; `measure` and `arrange` run no user code. Popups and lists are created, filled and re-filled only from public calls, handlers and `afterLayout()`. Signals are emitted from handlers or `afterLayout()`, never from `measure`/`arrange`.
- **Fluent helpers:** every public `Signal` a new widget declares has an `onName` helper returning that class; subclasses re-declare inherited helpers and setters returning their own type (`setTooltip` everywhere; `NumberField` and `ComboBox` re-declare TextField's `setPlaceholder`, `onChange`, `onSubmit`).
- **Target:** all of 2d lives in `widgetbox::core`, except `wb::sdl3::FileSystem` and `App::fileSystem` in `widgetbox::sdl3` (Decisions, "Packaging").
- **Builds:** `build` (GCC, SDL3 off), `build-clang` (Clang, SDL3, examples), `build-text-asan`, `build-asan-sdl3`. Every verification step first runs `cmake --build <dir>` and confirms it exited 0: a failed reconfigure or build leaves stale binaries that still pass. ctest's `-R` matches test-case names (doctest_discover_tests), not files, so each task runs its own files with `build/tests/widgetbox_core_tests -sf="*test_a.cpp"` and then the whole suite. ASan runs use `build-text-asan/tests/widgetbox_core_tests -sf="*test_a.cpp"` (the `=` form; the space form silently filters nothing) or `ctest --test-dir build-text-asan -R widgetbox_core_all`. SDL tests are filtered with `-R sdl3`; their case names do not carry the `sdl3: ` prefix ctest adds.
- **Numbers in text:** decimals are parsed and written by `src/core/number_detail.hpp` (Task 4: `parseDecimal`, `formatDecimal`, `evaluateExpression`), locale-free, with integer arithmetic and exact powers of ten; never `strtod`, `printf("%f")`, `std::stod` or `std::to_string(double)` (all locale- or format-dependent).
- **Paths:** core never calls the OS for a path; every path operation goes through `path.hpp` (Task 8) with an explicit `PathStyle`, so Windows rules are tested on every host.

## Review Focus

1. **Text that is not a clean number** (garbage, `1e400`, `--5`, `0,5`, an empty field, `nan`, an integer past 2^53, an expression dividing by zero, 10 000 nested parentheses). The field never holds NaN or infinity, a bad entry reverts to the last value with no `valueChanged`, a comma is a decimal point, and nothing depends on the C locale. Tests: Task 4, "parseDecimal and evaluateExpression refuse what is not a finite number", "a typed entry that does not evaluate reverts and emits nothing", "integer fields round and stay within plus or minus 2^53", "an expression nested past 64 levels is refused" (also 10 000 levels, and a non-finite intermediate), "parseDecimal reads plain, signed, comma and exponent forms" (also under a comma locale), "a mixed field commits a typed value equal to its value and an empty entry stays mixed".
2. **Widgets and dialogs going away mid-session** (a NumberField removed from its `valueChanged` during a scrub, a ComboBox removed from `itemChosen` with its list open, a ColorButton removed while its popup is open, a FileDialog closed while a listing is pending, a FileSystem answering after the dialog is gone). Nothing dangles, a session ends with `editEnded` once or not at all for a dead widget, popups go. Tests: Task 4, "removing a NumberField from valueChanged during a scrub is safe", "a throwing valueChanged handler during a scrub propagates and the release still ends the session once", "hiding a NumberField mid-scrub ends the session from afterLayout"; Task 5, "removing the ComboBox from itemChosen with its list open is safe"; Task 6, "removing a ColorButton while its popup is open is safe"; Task 10, "a listing that answers after the dialog closed is ignored" and "closing the dialog from its done callback is safe".
3. **Hostile and odd paths** (`..` past the root, `.. ` with trailing spaces and `...` on Windows, `CON` and `NUL`, `a:b` streams, mixed separators and case, UNC `\\server\share`, an empty path, the root's parent, a 4000-byte name). Lexical operations never escape a root, Windows rules refuse too much rather than too little, and the dialog shows an error instead of navigating. Tests: Task 8, "isPathWithin refuses dot-dot with trailing dots or spaces under Windows rules", "isPathWithin refuses device names and streams under Windows rules", "parentPath stops at the root and keeps a UNC share", "a 4000-byte name and a 2000-segment path normalise without recursion"; Task 10, "a path typed into the path field that cannot be listed shows the error and keeps the folder".
4. **Small windows and touch.** A file dialog in a 400 x 300 window, a colour picker popup taller than the window, a horizontal touch drag on a NumberField inside a vertically scrolling area. The card shrinks to 90 % and stays reachable, popups clamp and scroll, a horizontal drag scrubs and a vertical one scrolls. Tests: Task 7, "a resizable dialog never leaves the window and never shrinks below its minimum"; Task 6, "a ColorButton popup in a small window stays inside it"; Task 4, "a horizontal touch drag scrubs and a vertical one scrolls the enclosing area"; Task 10, "the file dialog fits a 400 by 300 window".
5. **Keyboard-only use and Escape order.** Every widget is operable without a pointer, focus stays in a ComboBox's field while its list shows, and Escape closes the innermost thing first (an open list, then an uncommitted edit, then the dialog). Inside a ColorButton's popup the window closes the popup first (its rule for every dismissible popup), so Escape there cancels the whole colour edit, uncommitted sub-field text included (Decisions "ColorButton"). Tests: Task 5, "Escape closes the list first and then bubbles"; Task 4, "Escape reverts an uncommitted entry and then bubbles", "Escape during a DragLabel scrub restores the target and ends uncommitted"; Task 6, "the colour area and strips move with the arrow keys"; Task 10, "the file dialog is operable from the keyboard".

---

## Decisions

- **Staging.** Design §6 lists 2d as one stage (property grid and inspector adapters, numeric drag fields, colour picker, editable ComboBox, file dialogs through a file-system adapter). Like 2a, 2b and 2c it is split. 2d-1 (11 tasks) is the widgets, the file system and the file dialogs, each usable on its own; 2d-2 (7 tasks) is the property grid, its adapters, custom editors, arrays and nested objects, undo, and the C++ registration helper, built from 2d-1's widgets.
- **Packaging (ruling on the reserved `widgetbox::editor`; the notes' default).** Everything in 2d lives in `widgetbox::core`, as all of 2a-2c does: the fields derive from `TextField` and use core's uninstalled helpers (`widget_text.hpp`, `overlay.hpp`, `number_detail.hpp`), the dialogs use the window's modal stack, and a static library costs nothing for unused widgets. `wb::sdl3::FileSystem` lives in `widgetbox::sdl3` (it calls SDL). With 2d the reserved target has no users left, so it is retired: no `widgetbox::editor` target is created; README's module list says the editor kit is in `widgetbox::core`, and the optional code module stays a separate `widgetbox::code` (2f), as the spec requires. Confirmed at the preflight (P2) against the overall design's module list (§6.1), as 2a-2 and 2c-1 ruled for their stages; the final review flags it to the user.
- **tooltipAt** (notes, From Layer 2c-1). `Widget` gains `virtual std::optional<TooltipSpot> tooltipAt(Vec2 windowPoint) const` (default nullopt) with `struct TooltipSpot { std::string text; Rect anchor; }` (window layout units). On every mouse or pen hover change and every Move over the same hovered widget, the window asks the hovered widget and then its ancestors, innermost first, with the pointer's window point: the first answer wins (an answer with empty text means "no tooltip here" and ends the walk); with no answer the `tooltip()` chain applies, anchored at the hovered widget's bounds, as today. An answer that differs from the pending or shown one (text or anchor) hides the tooltip and restarts the `kTooltipDelay` timer; the same answer changes nothing. The tooltip opens below the spot's anchor, centred, through `Popup::openNear`. `tooltipAt` runs during pointer routing: it must not throw or change the widget tree (documented). `TabBar` answers per tab (its tab rect, `TabInfo::tooltip`, else nullopt so the bar's own tooltip applies) and drops its `syncTooltip`/`userTooltip_` mechanism; `ItemView` answers the full text of a row, or of a table cell, whose text is elided, anchored at that row or cell (rows with delegate content answer nothing).
- **Popup::openNear.** `Popup& openNear(Widget& anchor, Rect windowRect, Placement p = Placement::Below)`: like `open()` (same refusals, throws, raise, auto-close when the anchor's `visibleBounds()` is empty, flip and clamp), but placed against `windowRect` instead of the anchor's bounds; the rect stays fixed while open (as `openAt`'s point); a later `open()` or `openAt()` drops it. The tooltip uses it; 2e's caret-anchored completion and hover pop-ups will (the hook 2d leaves for 2e).
- **TreeModel membership** (notes, 2b-2 accepted limit). `TreeModel` gains `virtual std::optional<bool> hasItem(ItemKey key) const` (default nullopt: the model cannot tell; `kRootItem` answers true); `TreeStore` overrides it with `contains(key) || key == kRootItem`. A `TreeView` whose model answers prunes, once per update from `afterLayout()` after a `childrenRemoved` (and after `reset`), the keys the model no longer has from its expansion set and its selection, shown or not (`selectionChanged` once when the selection changed), and a running tree drag drops them from `DraggedItems::keys` at the same time. tree_view.hpp's "the ids of removed items that were not shown cannot be known" paragraph is rewritten for both cases.
- **TreeView incremental row index** (notes, 2b-1 residual, "stays open for 2d's file browsers, if a host needs it"): **not done, stays open.** The file dialog lists folders in a `TableView` (no tree), and a host's lazy folder tree inserts a folder's children in one `childrenInserted` from its `expanding` handler, which tree_view.hpp already documents as the fast path. Recorded in the notes as "only if a host streams single inserts into a large expanded node".
- **TextField hook.** `protected: virtual Insets reservedInsets() const { return {}; }`: added inside the style's padding to form the text box (caret, selection, scroll, text-input area and hit-testing all use the reduced box); `measure` adds its left and right to the width. NumberField reserves its prefix, ComboBox its arrow.
- **Password fields** (notes, 1e-1 out of scope → 2d). `TextField& setPassword(bool)`: the field shows one U+2022 per caret stop of the text (the preedit too), caret stops and hit-testing use the masked string, Shortcut+C and +X are consumed and copy nothing, the double-click word selection selects all, undo is kept; `text()` and `selectedText()` still return the real text. A platform "secure input" hint (no IME, a password keyboard on phones) is out of scope (Layer 4, with the other text-input types).
- **Indeterminate Checkbox and ProgressBar, vertical Slider** (notes, 1e-1 out of scope → 2d). `Checkbox::setIndeterminate(bool)` draws the part `mixed` (a 8 x 2 dash in its foreground, centred in the 16 x 16 box, the part's background filling it) instead of the indicator; activating an indeterminate box checks it, clears the flag and emits `toggled(true)`; `setChecked` clears it. 2d-2 shows mixed booleans with it. `ProgressBar::setIndeterminate(bool)`: a fill segment 0.3 of the track's width sweeps left to right every `kSweepSeconds` 1.2 (position from `Context::time()`), repainted by a repeating Context timer at 1/60 s that runs only while the bar is in a window and effectively visible, cancelled on hide, removal and turning it off; it is started or stopped from `setIndeterminate`, `windowChanged` and `afterLayout()` (requested when the bar is shown again), never from `paint`, `measure` or `arrange`. `Slider::setOrientation(Orientation)` (default Horizontal): vertical measures {20, 160} plus the padding, the minimum is at the bottom, a press sets the value from y, Up/Down and the D-pad's up/down step (Up increases), Left/Right are not consumed.
- **Number text** (`src/core/number_detail.hpp`, internal; tested through `tests/core` with P1's include path from 2c-1):
  - `std::optional<double> parseDecimal(std::string_view)`: `[+-]? digits [('.' | ',') digits] ([eE] [+-]? digits)?` with at least one digit, surrounding spaces allowed; a ',' is a decimal point (so "0,5" is 0.5 in any locale). Correctly rounded when the significant digits fit 2^53 and the decimal exponent is within ±22 (one exact multiply or divide); otherwise at most 1 ulp off (the mantissa's first 19 digits times exact powers of ten, the remaining digits only counted), checked by test against the literals of extreme values; should an implementation not meet it, the bound documented in number_detail.hpp is weakened to "a few ulp" instead. nullopt for anything else, or a result that is not finite.
  - `std::string formatDecimal(double v, int maxDecimals, bool trimZeros = true)`: fixed notation from `llround(v * 10^d)` split into integer and fraction digits when |v| < 1e15, where d starts at `maxDecimals` and is lowered until |v| * 10^d < 2^53 (so the scaled value is an exact integer in a double and `llround` never overflows); otherwise `m.mmmmme[+-]N` with 6 significant digits from the same integer method; `-0` prints `0`; NaN and infinities are never passed (callers keep values finite).
  - `std::optional<double> evaluateExpression(std::string_view)`: numbers as above, binary `+ - * /`, unary `+ -` (at most one sign per operand: `"--5"` and `"+-5"` are refused, `"-(1.5)"` and `"2*-3"` accepted), parentheses, spaces; nesting deeper than 64 levels, division by zero, or a non-finite intermediate or result give nullopt.
- **NumberField** (design §2 goal 6). A `TextField` showing a number. Values are `double`, always finite and inside [minimum, maximum] (defaults ±infinity, i.e. unbounded); `setInteger(true)` rounds every value to an integer and clamps the range to ±2^53; `setStep(s)` (default 0: none) snaps values to `minimum + k * step` when the minimum is finite, else to `k * step`; `setDecimals(n)` (default 3, clamped to [0, 9]; 0 for integers) is what it displays (trailing zeros trimmed). Text shown: `prefix` (a short label drawn inside the field on the left, part `prefix`, e.g. "X") and the formatted value; while mixed (`setMixed(true)`, for multi-object editing in 2d-2) the text is empty and the placeholder is "\u2014"; a typed entry that evaluates is then always one session, even when it equals `value()`, and clears mixed; one that does not evaluate (an empty entry included) restores the empty mixed display with no signal; Up/Down and scrubs start from `value()` and clear mixed. With finite minimum and maximum, the part `fill` draws the value's fraction under the text (Blender's slider look).
  - **Scrubbing.** While the field is not focused, a mouse or pen press does not focus it (`focusOnPress()` false) and shows `Cursor::ResizeH`; moving past `kDragThreshold` horizontally starts a session (`editBegun`), the value follows `start + dx * speed * mult` (mult 10 with Shift, 0.1 with Alt), rounded and snapped, each change emitting `valueChanged`; the release ends it with `editEnded(true)`; Escape (`cancelPointerGesture`) restores the start value (`valueChanged(start)` when it differs) and ends with `editEnded(false)`. A release without scrubbing focuses the field and selects all (typing mode). `speed` is `dragSpeed()` when set (> 0), else `step * 0.25` when there is a step, else `(max - min) / 400` for a finite range, else `max(|start|, 1) * 0.01`, per layout unit. Touch: a Down is never consumed; a Move whose horizontal travel passes `kDragThreshold` while exceeding its vertical travel scrubs (and is consumed from then on); otherwise the Moves are not consumed, so an enclosing ScrollArea pans; a tap focuses for typing. No pointer warping (no platform call for it; Wayland forbids it): the drag stops changing the value only where the pointer stops (captured, so leaving the window keeps working). A dropped capture (`captureDropped`, which runs no user code) keeps the value reached and owes `editEnded(true)`, emitted from `afterLayout()` (nothing when the field is being destroyed); the same holds for DragLabel, the colour area and strips, and a dialog's move or resize (which keeps its rect).
  - **Signals and exceptions.** Every signal is emitted after the field's state is updated. An exception from a handler propagates and leaves an open session open (the value as set); the next release or Escape ends it, once.
  - **Typing.** While focused it is a TextField. Enter, Tab-away and blur commit: the text is evaluated (`evaluateExpression`); a result is rounded, snapped, clamped, and when it differs from the value it is one session (`editBegun`, `valueChanged`, `editEnded(true)`); text that does not evaluate reverts to the formatted value with no signal. Escape while the text differs from the formatted value reverts it and is consumed; otherwise it bubbles (a dialog closes). Up/Down step by `step` when there is one, else by 1, PageUp/PageDown by 10 of those, each press its own session. The wheel is not used (it scrolls the inspector). `setValue` while an entry differs from the formatted value updates `value()` and keeps the entry text (the commit compares against the new value); `editing()` means only "a session is open". `setText` is re-declared (returning `NumberField&`): the text is evaluated and, on success, applied as `setValue`; otherwise it is ignored.
  - Cursor: `ResizeH` while not focused, `IBeam` while focused.
- **DragLabel.** A `Label` that scrubs a `NumberField` (Unity's "drag on the label"): `setTarget(NumberField*)` (cleared when the target is destroyed); cursor `ResizeH` while it has a target; a press-drag on it drives the target through `NumberField::beginScrub()`, `scrubBy(float dxLayout, Modifiers)`, `endScrub(bool commit)` (public, so hosts can drive scrubbing from their own handles); `beginScrub()` emits `editBegun` and is called only once the drag passes `kDragThreshold`; a click (no drag) calls none of them and focuses the target. Escape during its scrub (`cancelPointerGesture`) calls `endScrub(false)` and is consumed. Touch as NumberField.
- **ComboBox** (design §2 goal 6, notes "editable ComboBox"). A `TextField` with a drop-down list of items. The list is a `Popup` (in the window's overlay, Dropdown's lifetime pattern: created on first open, removed by `~ComboBox`, moved by `windowChanged`) holding an internal `detail::ComboList`, a `ListView` whose `focusOnPress()` is false, so focus never leaves the field (ItemView's press, tap and long-press paths, which call `focus()` themselves, now do so only when `focusOnPress()` is true), and whose `rowsActive()` is true (a new protected ItemView hook, default "focus is within the view", that decides the rows' "inactive" tag), so its highlight never draws in the inactive look; it matches the field's width and shows at most `kMaxVisibleRows` 10 rows. Its rows are the items filtered by the text (`setFilter`: `ShowAll`, `Prefix`, `Contains` (default); ASCII case-insensitive). Typing opens it when any item matches and closes it when none does (typing highlights nothing); Down (or Alt+Down, F4, a click on the arrow part) opens it unfiltered, highlighting `currentIndex()`'s row when it is shown, else row 0; while open, Down with no highlight highlights row 0, and Up/Down move the highlighted row (the list's selection, clamped, scrolled into view), Enter chooses the highlighted row, a click chooses a row, Escape closes the list (consumed; a second Escape bubbles). Choosing sets the text, closes the list, emits `itemChosen(index)` then `committed(text)`. Enter with no highlight, Tab-away and blur commit the typed text (`committed`, only when it changed since the last commit). Text set from code is the new baseline: `setText` is re-declared (returning `ComboBox&`, emitting nothing) and, like `setCurrentIndex`, resets it. `setCustomTextAllowed(false)`: committing text that is not an item (exact, case-sensitive) reverts to the last committed text and emits nothing. The arrow (a 10 x 6 chevron, part `arrow`) sits in a reserved right inset of 24.
- **Colours.** `ColorF { float r = 0, g = 0, b = 0, a = 1; }` (color.hpp) holds a picker's value in sRGB-encoded floats, components ≥ 0, above 1 only in HDR; `ColorF::from(Color)` and `toColor()` (clamped to [0, 1], rounded). `Hsv { float h, s, v; }` with h in [0, 360), s and v in [0, 1]; `toHsv(ColorF)` and `fromHsv(Hsv, float alpha)`. `parseHexColor` takes `#RGB`, `#RGBA`, `#RRGGBB`, `#RRGGBBAA` (the `#` optional, any case); `formatHexColor(ColorF, bool withAlpha)` writes upper case `#RRGGBB` or `#RRGGBBAA` from the clamped colour. A picker keeps its own hue while saturation or value is 0 (grey has no hue), so dragging to black and back does not lose it.
- **Gradient fill.** `Painter::fillGradient(Rect r, Color topLeft, Color topRight, Color bottomLeft, Color bottomRight)`: a pixel-aligned quad (as `fillRect`) with one colour per corner, interpolated by the rasteriser linearly across each of its two triangles (not bilinearly: exact when two adjacent corners are equal, as documented in painter.hpp); the picker draws its area, strips and alpha ramps with it, no texture needed (so it runs headless and on every backend). The saturation-value area is two layers (white to the hue horizontally, then transparent to black vertically) and the hue strip six segments, so no diagonal seam shows.
- **ColorPicker.** A composite: the saturation-value area (internal `detail::ColorArea`, typeName "ColorArea", focusable, parts `marker`), the hue strip and the alpha strip (internal `detail::ColorStrip`, typeName "ColorStrip", tags `hue` and `alpha`, parts `thumb`, `checker`), the old and new colour previews (part `preview`; a click on the old one restores it), a hex `TextField`, a mode `Dropdown` ("RGB", "HSV") and three or four `NumberField`s with `DragLabel`s (the channel letters are the DragLabels' text; the fields carry no prefix) (RGB 0-255 integers, or H 0-360, S and V 0-100; A 0-100 when alpha is on), an "Intensity" NumberField in stops [-10, 10] when HDR is on (the displayed base colour is the value divided by 2^intensity, intensity = log2 of the largest component when above 1, else 0), and the host's swatches (`setSwatches`, buttons that apply a colour). Dragging in the area or a strip captures the pointer (touch too, as Slider) and is one session; arrows move the focused area (S and V by 0.01, Shift 0.1) or strip (hue by 1, alpha by 0.01; Shift ×10), each press a session. Every sub-field's own session is forwarded as the picker's (`editBegun`, `colorChanged`, `editEnded`). An eyedropper needs a screen read no platform call offers: out of scope.
- **ColorButton.** A swatch button (part `swatch` over a `checker` when the colour is translucent, half the swatch opaque and half with alpha, as most editors show) that opens a ColorPicker in a `Popup` below it (Dropdown's lifetime pattern). The popup's session: the first change emits `editBegun`, every change `colorChanged` (live preview); closing it by a click outside, Enter or the button again commits (`editEnded(true)`), Escape restores the colour at open (`colorChanged` with it, `editEnded(false)`). Closing with no change since open emits neither `colorChanged` nor `editEnded`, and the picker's own sub-sessions never end the button's session. Escape reaches the popup before any focused sub-field (the window closes the topmost dismissible popup first), so Escape while typing in the hex field or a NumberField cancels the whole popup edit, uncommitted sub-field text included (documented in color_picker.hpp and the guide). Telling Escape from a click outside needs a Popup hook: `protected: virtual void dismissByKey()` (default `close()`), which the window's Escape, Back and gamepad-B path calls on the topmost dismissible popup instead of `close()`; the ColorButton's internal popup overrides it to `close(false)` on its button. `setMixed(true)` draws a diagonal hatch (2d-2's mixed colours) until a colour is set.
- **Movable and resizable dialogs** (notes, 2a-2 out of scope → 2d, needed by the file dialog). `Dialog::setMovable(bool)` (default false): a press on the title row past `kDragThreshold` moves the card (`Cursor::Move` over it), kept so that `kKeepVisible` 32 of its title stays inside the dialog's bounds; `setResizable(bool)` (default false): edges within `kResizeZone` 6 (touch `kTouchResizeZone` 12) of the card and its corners resize it (the 2c-1 resize cursors), never below `kMinCardSize` {240, 160} nor the title's width, a grip (part `grip`, three diagonal lines) at the bottom-right corner; `setCardSize(std::optional<Size>)` sets the size (clamped to 90 % of the window as before); `resetPlacement()` centres it again. Escape during a move or resize restores the start rect, is consumed, and does not reject. A moved or resized card keeps its place across close and re-open while the Dialog lives; a window shrink clamps it from `afterLayout()` (never from `arrange`). Defaults keep every existing dialog unchanged.
- **Paths** (`path.hpp`; notes "Windows root confinement" → 2d). `enum class PathStyle { Posix, Windows };` `PathStyle nativePathStyle()` (Windows when `_WIN32`, a compile-time answer, no OS call). Lexical helpers, each taking the style: `normalizePath` (drops "." segments and resolves ".." lexically, keeps the root: "/", a drive "C:" with or without a separator, or a UNC "\\server\share"; Windows writes '\' and accepts both separators), `joinPath`, `parentPath` (the root's parent is the root), `fileName`, `fileExtension` (".png", empty for none and for dot files such as ".profile"), `isAbsolutePath`, `pathsEqual`, `isPathWithin(root, path)`. Windows rules for comparison: ASCII case-insensitive; a segment loses its trailing dots and spaces before it is compared or resolved, and a segment made only of dots and spaces with two or more dots counts as ".."; `isPathWithin` is false (refusing too much, never too little) when a segment past the root is a device name (`CON`, `PRN`, `AUX`, `NUL`, `COM1`-`COM9`, `LPT1`-`LPT9`, any extension, any case), holds a ':' (a stream), or looks like an 8.3 short name ('~' followed by a digit), since each can alias a path outside the root. `matchesFilePattern(name, pattern)`: `*` and `?`, ASCII case-insensitive on every platform (so "*.png" matches "SHOT.PNG"). ThemeFile's root confinement (`insideRoot` in theme_parse.cpp) becomes `isPathWithin(root, path, nativePathStyle())`, and `ThemeParseOptions` gains `PathStyle pathStyle = nativePathStyle()` so tests pin both. `isPathWithin` keeps `insideRoot`'s relative-root semantics in both styles: "" is the current directory, and a relative root never contains an absolute path or one that starts with "..". `joinThemePath` stays dual-separator; under Posix rules (the default on Linux) a drive "C:" is an ordinary segment and '\' an ordinary character, so the existing drive-letter checks in test_theme_parse.cpp pin `PathStyle::Windows`.
- **FileSystem** (design §5, §6 "File dialogs"). An interface in core (`file_system.hpp`), held by `std::shared_ptr` (the dialog keeps it alive while it lists):
  - `pathStyle()`, `places()` (labelled locations: home, desktop, documents, downloads, then the roots), `stat(path)` → `std::optional<FileInfo>`, `listDirectory(path, done)`, `makeDirectory(path)` (default false), `formatTime(std::int64_t unixSeconds)` (default: UTC `YYYY-MM-DD HH:MM`, by integer civil-from-days arithmetic), `showSystemPicker(options, done)` (default false).
  - `listDirectory` calls `done(DirectoryListing)` exactly once, on the UI thread, either before it returns or later (a host posts from a worker with `Context::post`); callers handle both. A listing holds the entries (name, kind, size, modified time in Unix seconds when known, hidden) or an error message.
  - **System pickers** (design §6 "File dialogs on phones"): `openFileDialog` first calls `fs->showSystemPicker(options, done)`; when that returns true the host's picker owns the request (Android's Storage Access Framework, the iOS document picker, a native desktop dialog) and no dialog is drawn. 2d ships no system picker: the hook is the design's hand-off point.
  - `MemoryFileSystem` (core): a Posix-style tree built with `addDirectory`, `addFile(path, size, modified)`, `remove`; `setListError(path, message)`; `setDeferred(Context*)` answers listings through `Context::post` (so the asynchronous path is tested without threads); `listCount()` for counted tests; `stat` of a missing path is nullopt. Hosts can use it for virtual and asset file systems.
  - `wb::sdl3::FileSystem` (widgetbox::sdl3): `SDL_EnumerateDirectory` with `SDL_GetPathInfo` per entry (kind, size, `modify_time` in Unix seconds by integer floor division by `SDL_NS_PER_SECOND`, so times before 1970 floor), `SDL_CreateDirectory`, places from `SDL_GetUserFolder` (home, desktop, documents, downloads; skipped when SDL answers null) and the roots ("/" on POSIX; on Windows each drive letter C to Z whose `"X:\\"` `SDL_GetPathInfo` answers, A and B skipped so no floppy is probed), `formatTime` in local time through `SDL_TimeToDateTime(..., true)`, hidden = a name starting with '.'. It lists synchronously on the UI thread; a background worker is a later decision (no measured need, and a host can wrap it). `wb::App::fileSystem()` returns a shared instance. On phones it lists the app's own storage; WidgetBox-drawn dialogs remain desktop-targeted, per the design.
- **File dialogs.** `openFileDialog(Window&, std::shared_ptr<FileSystem>, FileDialogOptions, std::function<void(const FileDialogResult&)> done)` returns the `FileDialog*` it opened (null when a system picker took the request). `FileDialog` is a `Dialog` (typeName stays "Dialog", movable and resizable, default card {720, 480}) holding: a navigation row (Back, Forward, Up, an editable path `TextField`, Refresh, New Folder in Save and SelectFolder modes, a "Show hidden" Checkbox), a horizontal `Splitter` of a places `ListView` (160 wide) and a `TableView` (Name stretch, Size 80 right-aligned, Modified 140; folders always before files, also when sorted descending: TableView then calls `less(b, a)`, so the columns' comparators read `table().sortOrder()` and invert their folder-versus-file term; names in `naturalLess` order by default; header sorting on), a bottom row ("Name:" `ComboBox` completing from the listed names, a filter `Dropdown`), a status `Label` tagged `file-error`, and the Open/Save/Select Folder and Cancel buttons.
  - Modes (`FileDialogMode`): `Open` (one file), `OpenMultiple`, `Save`, `SelectFolder`. Filters (`FileFilter { std::string name; std::vector<std::string> patterns; }`, empty: all files) hide non-matching files (never folders). Save appends `defaultExtension` (or the selected filter's first `*.ext`) to a name without an extension, and asks before replacing an existing file (`showMessage` "Replace"/"Cancel") when `confirmOverwrite` (default true).
  - Navigation: double-click or Enter on a folder enters it; on a file accepts (Open modes); Backspace or Alt+Up in the table goes up; Alt+Left/Alt+Right go back and forward; a path typed into the path field (Enter) is `stat`ed first: a file is accepted in Open and Save modes; a folder, or a nullopt answer, is navigated to, and the listing's error (such as "No such folder: /nope") shows in the status label; the places list navigates on selection. Each navigation lists asynchronously: a generation counter drops any answer that is not the newest, an error keeps the current folder and shows the message in the status label, and the dialog ignores answers after it closed (a weak alive token).
  - Accepting fills `FileDialogResult { bool accepted; std::vector<std::string> paths; std::size_t filterIndex; std::string directory; }` (absolute, normalised paths in the file system's style); Cancel, Escape and closing give `accepted = false`. `done` runs once, after the dialog closed; the dialog removes itself (deferred) after it.
  - Selection: the table's selection (Single, or Multi for `OpenMultiple`) fills the name field (several names quoted and space-separated); in SelectFolder mode the accepted folder is the selected one, else the current one. Type-ahead in the table is not provided (ItemView takes no text input); typing goes to the name field.
- **Out of scope, recorded:** the property grid and its adapters (2d-2); a system picker implementation and file dialogs designed for phones (Layer 4, through `showSystemPicker`); platform text-input types (numeric and password keyboards, no IME for passwords; Layer 4); an eyedropper; pointer warping for endless scrubbing; thumbnail and icon views in the file dialog (`FileDialogOptions::folderIcon` and `fileIcon` give folder and file icons; a host composes an asset browser from `GridView`, design §2 goal 5); a background listing worker in `sdl3::FileSystem`; the TreeView incremental row index (above); a non-menu popup above an open Menu (notes, "From Layer 2a": no 2d widget opens one inside a menu, so it stays open as "if form widgets are ever embedded in menus").

---

## File Structure

```
include/widgetbox/widget.hpp        TooltipSpot, Widget::tooltipAt
include/widgetbox/popup.hpp         Popup::openNear, Popup::dismissByKey
include/widgetbox/tab_bar.hpp       TabBar tooltips through tooltipAt
include/widgetbox/item_view.hpp     ItemView::tooltipAt (elided rows and cells), rowsActive, press focus through focusOnPress
include/widgetbox/item_model.hpp    TreeModel::hasItem, TreeStore::hasItem
include/widgetbox/tree_view.hpp     pruning keys the model no longer has
include/widgetbox/text_field.hpp    reservedInsets hook, password mode
include/widgetbox/widgets.hpp       Checkbox and ProgressBar indeterminate, Slider orientation
include/widgetbox/number_field.hpp  (new) NumberField, DragLabel
include/widgetbox/combo_box.hpp     (new) ComboFilter, ComboBox
include/widgetbox/color.hpp         ColorF
include/widgetbox/painter.hpp       Painter::fillGradient
include/widgetbox/color_picker.hpp  (new) Hsv, toHsv, fromHsv, parseHexColor, formatHexColor, ColorPicker, ColorButton
include/widgetbox/dialog.hpp        movable and resizable dialogs
include/widgetbox/path.hpp          (new) PathStyle and the path helpers
include/widgetbox/file_system.hpp   (new) FileKind, FileInfo, DirectoryListing, FilePlace, FileFilter, FileDialogMode,
                                    FileDialogOptions, FileDialogResult, FileSystem, MemoryFileSystem
include/widgetbox/file_dialog.hpp   (new) FileDialog, openFileDialog
include/widgetbox/widgetbox.hpp     includes the new headers
include/widgetbox/sdl3.hpp, app.hpp sdl3::FileSystem, App::fileSystem
src/core/number_detail.hpp, popup.cpp, tab_bar.cpp, item_view.cpp, item_model.cpp, tree_view.cpp, text_field.cpp,
  toggles.cpp, range_widgets.cpp, painter.cpp, color.cpp, dialog.cpp, theme_parse.cpp, themes_builtin.cpp, input.cpp, focus.cpp
src/core/number_field.cpp, combo_box.cpp, color_picker.cpp, path.cpp, file_system.cpp, file_dialog.cpp (new)
src/sdl3/file_system.cpp (new), src/sdl3/app.cpp, src/sdl3/CMakeLists.txt
CMakeLists.txt (library sources are listed; tests are globbed)
tests/core/test_tooltip.cpp, test_popup.cpp, test_list_view.cpp, test_tree_view.cpp, test_item_view_drag.cpp, test_text_field.cpp, test_toggles.cpp,
  test_range.cpp, test_painter.cpp, test_dialog.cpp, test_theme_parse.cpp, test_theme_file_examples.cpp;
  test_number.cpp, test_number_field.cpp, test_combo_box.cpp, test_color_picker.cpp, test_path.cpp,
  test_file_system.cpp, test_file_dialog.cpp (new)
tests/sdl3/test_file_system.cpp (new), tests/mobile/smoke_app.cpp
examples/editor_shell/main.cpp, examples/theme_switcher/main.cpp, examples/theme_switcher/themes/widgets.wbtheme
README.md, docs/guides/theming.md, docs/guides/editing-widgets.md (new), docs/superpowers/notes/2026-10-21-layer1a-followups.md
```

---

### Task 1: Per-position tooltips and Popup::openNear

**Files:**
- Modify: `include/widgetbox/widget.hpp`, `include/widgetbox/popup.hpp`, `src/core/popup.cpp` (`openNear`, the window's tooltip path), `src/core/input.cpp` (the Move path asks `tooltipAt`), `include/widgetbox/context.hpp` (the tooltip comment; the pending spot), `include/widgetbox/tab_bar.hpp`, `src/core/tab_bar.cpp`, `include/widgetbox/item_view.hpp`, `src/core/item_view.cpp`
- Test: `tests/core/test_tooltip.cpp`, `tests/core/test_popup.cpp`, `tests/core/test_tab_bar.cpp`, `tests/core/test_table_view.cpp`, `tests/core/test_list_view.cpp`

**Interfaces:**
- Consumes: `Window::hoverChangedForTooltip`, `showTooltip`, `hideTooltip`, `tooltipSource_`, `detail::TooltipPopup`, `Popup::openWith`/`place`/`placeAtPoint`, `TabBar::tabRect`/`tabAt`, `TabInfo::tooltip`, `ItemView::indexAt`/`itemRect`, `ViewItem::cells()`, `detail::measureText`.
- Produces (widget.hpp): `struct TooltipSpot { std::string text; Rect anchor; };` `virtual std::optional<TooltipSpot> tooltipAt(Vec2 windowPoint) const { return std::nullopt; }` (public, per Decisions "tooltipAt").
- Produces (popup.hpp): `Popup& openNear(Widget& anchor, Rect windowRect, Placement p = Placement::Below);` per Decisions.
- Produces (behaviour): TabBar's tooltip follows the hovered tab without a hover change (the tab_bar.hpp paragraph "a changed text shows from the next hover change" is replaced); `TabBar::setTooltip` stays, returning `TabBar&`. ItemView rows and table cells whose text is elided show their full text.

- [ ] **Step 1: Write the failing tests:**
  - test_tooltip.cpp (a `SpotWidget` test widget answering "left" over its left half and "right" over its right half, anchors the halves; FakePlatform, MonoTestFont):
    - "tooltipAt answers per position and the tooltip opens below the spot": rest over the left half for `kTooltipDelay`: the tooltip shows "left", its top is the left half's bottom plus the popup gap, centred on it.
    - "moving to another spot hides the tooltip and restarts the delay": after it shows, a Move to the right half: hidden at once; after `update(0.3)` none, after `update(0.3)` more "right".
    - "the same spot keeps the tooltip while the pointer moves inside it".
    - "an empty answer stops the walk and an absent one falls back to tooltip()" (a parent with `setTooltip("parent")` around a child answering empty text: none; answering nullopt: "parent").
    - "an ancestor's tooltipAt answers for a hovered child" (a child without either).
  - test_popup.cpp: "openNear places the popup against a rect and flips when it does not fit" (a rect 10 units above the window's bottom: the popup opens Above it); "openNear closes when its anchor is hidden".
  - test_tab_bar.cpp: "a tab's tooltip follows the hovered tab without a hover change" (two tabs with tooltips "a" and "b": rest on tab 0 → "a"; Move onto tab 1 → hidden, then "b").
  - test_table_view.cpp: "an elided cell shows its full text as a tooltip and a cell that fits shows none".
  - test_list_view.cpp: "an elided list row shows its full text as a tooltip and a row that fits shows none".
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `wb::TooltipSpot`.
- [ ] **Step 3: Implement** as specified (the window keeps the pending spot beside `tooltipSource_`; `TooltipPopup` opens with `openNear(src, spot.anchor, Placement::Below)` and `Align::Center`).
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_tooltip.cpp,*test_popup.cpp,*test_tab_bar.cpp,*test_table_view.cpp,*test_list_view.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_tooltip.cpp,*test_popup.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): per-position tooltips (Widget::tooltipAt) and Popup::openNear; tab and elided-row tooltips use them`

---

### Task 2: TreeModel membership and pruning removed keys

**Files:**
- Modify: `include/widgetbox/item_model.hpp`, `src/core/item_model.cpp`, `include/widgetbox/tree_view.hpp`, `src/core/tree_view.cpp`, `src/core/item_view.cpp` (the drag's keys), `include/widgetbox/drag_drop.hpp` (the `DraggedItems` comment)
- Test: `tests/core/test_tree_view.cpp`, `tests/core/test_item_view_drag.cpp`

**Interfaces:**
- Consumes: `TreeView::expanded_`, `onRemoved`, `onReset`, `ItemView::selection()`/`setSelection`, the drag's `DraggedItems`.
- Produces (item_model.hpp): `virtual std::optional<bool> TreeModel::hasItem(ItemKey key) const { return std::nullopt; }` (kRootItem: models that answer say true); `std::optional<bool> TreeStore::hasItem(ItemKey key) const override;`. Behaviour per Decisions "TreeModel membership": pruning once per update from `afterLayout()`.

- [ ] **Step 1: Write the failing tests:**
  - test_tree_view.cpp: "an item removed under a collapsed parent leaves the expansion set and the selection" (A expanded then collapsed with child B expanded and B selected through `setSelection`; `store->remove(B)`; `update(0)`: `isExpanded(B)` false, `selection()` empty, `selectionChanged` once); "a host model that cannot tell keeps unshown keys as before" (a TreeModel subclass without `hasItem`: B stays selected); "removing many items prunes once per update" (counted: 500 single removals then `update(0)` call `hasItem` at most 2 x (expanded + selected) times per update).
  - test_item_view_drag.cpp: "a tree drag drops keys of items removed while hidden" (drag B and C, collapse their parent, remove C: at the drop `DraggedItems::keys == {B}`).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `TreeModel::hasItem`.
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_tree_view.cpp,*test_item_view_drag.cpp,*test_item_model.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_tree_view.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): TreeModel::hasItem; tree views and drags drop keys of items removed while hidden`

---

### Task 3: Form additions: the TextField hook, password fields, indeterminate Checkbox and ProgressBar, vertical Slider

**Files:**
- Modify: `include/widgetbox/text_field.hpp`, `src/core/text_field.cpp`, `include/widgetbox/widgets.hpp`, `src/core/toggles.cpp`, `src/core/range_widgets.cpp`, `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`
- Test: `tests/core/test_text_field.cpp`, `tests/core/test_toggles.cpp`, `tests/core/test_range.cpp`

**Interfaces:**
- Consumes: TextField's `contentBox`, `stops`, `displayText`, `copy`; `detail::Toggle::paintIndicator`/`styleParts`; `Slider::setFromX`, `keyStep`; `Context::addTimer`/`cancelTimer`; `Orientation` (widgets.hpp).
- Produces (text_field.hpp): `protected: virtual Insets reservedInsets() const { return {}; }`; `TextField& setPassword(bool on);` `bool password() const;` per Decisions.
- Produces (widgets.hpp): `Checkbox& Checkbox::setIndeterminate(bool);` `bool indeterminate() const;` (Checkbox's `styleParts()` `{"indicator", "mixed"}`); `ProgressBar& setIndeterminate(bool);` `bool indeterminate() const;` `static constexpr double ProgressBar::kSweepSeconds = 1.2;`; `Slider& Slider::setOrientation(Orientation);` `Orientation orientation() const;`. The headers' "(Layer 2)" mentions of these are rewritten.
- Built-in rule (and widgets.wbtheme, triple `{"Checkbox", "", "mixed"}`): `Checkbox::mixed {background primary, foreground onPrimary, border primary, borderWidth 1, radius radiusSm}`.

- [ ] **Step 1: Write the failing tests:**
  - test_text_field.cpp: "reservedInsets narrows the text box" (a subclass reserving {20, 0, 30, 0}: measure is 50 wider; a click 5 units inside the left border puts the caret at 0; the text input area's x starts 20 further in); "a password field shows bullets and copies nothing" (text "abc": painted glyph run of three U+2022; Shortcut+C leaves FakePlatform's clipboard empty and is consumed; Shortcut+X removes nothing; `text() == "abc"`); "a password field's double click selects all".
  - test_toggles.cpp: "an indeterminate checkbox draws the mixed part and a click checks it" (`indeterminate()` false and `checked()` true after, `toggled(true)` once); "setChecked clears indeterminate".
  - test_range.cpp: "an indeterminate progress bar sweeps and stops its timer when hidden" (two paints 0.3 s apart draw the fill at different x; hidden: `ctx.timeUntilNextTimer()` is empty; shown again: after `update(0)` the timer runs and the sweep resumes); "a vertical slider measures 20 by 160 and steps with Up and Down" (Up from 0.5 with step 0.1 → 0.6; Left not consumed; a press at the top sets the maximum).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `TextField::setPassword`.
- [ ] **Step 3: Implement** as specified, plus the rule in all three places.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_text_field.cpp,*test_ime.cpp,*test_toggles.cpp,*test_range.cpp,*test_theme_file_examples.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_text_field.cpp,*test_range.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): TextField reservedInsets and password mode; indeterminate Checkbox and ProgressBar; vertical Slider`

---

### Task 4: Locale-free numbers, NumberField and DragLabel

**Files:**
- Create: `include/widgetbox/number_field.hpp`, `src/core/number_field.cpp`, `tests/core/test_number.cpp`, `tests/core/test_number_field.cpp`
- Modify: `src/core/number_detail.hpp`, `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Task 3 (`TextField::reservedInsets`), `TextField` (`setText`, `selectAll`, `focusChanged`, `handleEvent`, `paintContent`), `Widget::focusOnPress`, `cancelPointerGesture`, `captureDropped` (runs no user code: the owed `editEnded` goes out from `afterLayout()`), `requestAfterLayout`, `kDragThreshold` (drag_drop.hpp), `Label`.
- Produces (number_detail.hpp): `std::optional<double> parseDecimal(std::string_view);` `std::string formatDecimal(double v, int maxDecimals, bool trimZeros = true);` `std::optional<double> evaluateExpression(std::string_view);` `inline constexpr int kMaxExpressionDepth = 64;` per Decisions "Number text".
- Produces (number_field.hpp):
  - `class NumberField : public TextField`: `explicit NumberField(double value = 0);` `NumberField& setValue(double)` (NaN ignored; rounds, snaps, clamps; emits nothing; ends nothing), `double value() const`, `NumberField& setRange(double min, double max)` (NaN means unbounded on that side; reversed swapped; re-clamps without emitting), `double minimum() const`, `double maximum() const`, `NumberField& setStep(double)`, `double step() const`, `NumberField& setInteger(bool)`, `bool integer() const`, `NumberField& setDecimals(int)`, `int decimals() const`, `NumberField& setDragSpeed(double)` (0: the default rule), `double dragSpeed() const`, `NumberField& setPrefix(std::string)`, `const std::string& prefix() const`, `NumberField& setMixed(bool)`, `bool mixed() const`, `bool editing() const` (a session is open); `void beginScrub(); void scrubBy(float dxLayout, Modifiers mods); void endScrub(bool commit);`; `Signal<> editBegun; Signal<double> valueChanged; Signal<bool> editEnded;` with `onEditBegun`, `onValueChanged`, `onEditEnded`; re-declares `setTooltip`, `setPlaceholder`, `onChange`, `onSubmit`, and `NumberField& setText(std::string)` (evaluated; applied as `setValue` on success, else ignored); `static constexpr float kNumberContentWidth = 64;` typeName `"NumberField"`, `Role::TextField`, `styleParts()` `{"selection", "placeholder", "prefix", "fill"}`; `cursor()` per Decisions; `measure` is `kNumberContentWidth` plus the reserved prefix and the padding wide, one line high.
  - `class DragLabel : public Label`: `explicit DragLabel(std::string text, NumberField* target = nullptr);` `DragLabel& setTarget(NumberField*)`, `NumberField* target() const`; `setTooltip` re-declared; `cancelPointerGesture` (Escape: `endScrub(false)`) and `captureDropped` overridden; typeName `"DragLabel"`.
- Built-in rules (and widgets.wbtheme, triples for NumberField: `{"NumberField", "", ""}`, `{"NumberField", "", "selection"}`, `{"NumberField", "", "placeholder"}`, `{"NumberField", "", "prefix"}`, `{"NumberField", "", "fill"}`; `{"DragLabel", "", ""}`): NumberField takes TextField's six rules (base, `:hover`, `:focus`, `:disabled`, `::selection`, `::placeholder`) through the shared loop (written out after TextField's in widgets.wbtheme); `NumberField::prefix {foreground textMuted, padding {0, 0, 6, 0}}`; `NumberField::fill {background highlight}`; `DragLabel {background transparent, foreground text}`; `DragLabel:pressed {foreground primary}`.

- [ ] **Step 1: Write the failing tests:**
  - test_number.cpp:
    - "parseDecimal reads plain, signed, comma and exponent forms": `"12.5" → 12.5`, `" -3 " → -3`, `"0,5" → 0.5`, `"1e3" → 1000`, `"2.5E-2" → 0.025`, `"0.1"` equals the literal `0.1` exactly; under `std::setlocale(LC_NUMERIC, "de_DE.UTF-8")` (skipped when unavailable; the locale restored by a scope guard) `"0.5" → 0.5`.
    - "parseDecimal stays within one ulp past the exact range": `"1e-300"`, `"1.7976931348623157e308"`, `"4.9e-324"` and a 30-digit mantissa each within 1 ulp of the literal.
    - "parseDecimal and evaluateExpression refuse what is not a finite number": `""`, `"abc"`, `"--5"`, `"+-5"`, `"1e400"`, `"nan"`, `"1..2"`, `"(1"`, `"1/0"`, `"1e308*10"` → nullopt.
    - "evaluateExpression follows precedence and parentheses": `"2+3*4" → 14`, `"(2+3)*4" → 20`, `"-(1.5)" → -1.5`, `"10/4" → 2.5`, `"2*-3" → -6`.
    - "an expression nested past 64 levels is refused" (65 pairs → nullopt, 64 → the value, 10 000 pairs → nullopt without recursing that deep).
    - "formatDecimal writes fixed and exponent forms locale-free": `(1.5, 3) → "1.5"`, `(2, 3) → "2"`, `(-0.0, 2) → "0"`, `(0.125, 2) → "0.13"`, `(1e20, 3) → "1e+20"`, `(123456.0, 0) → "123456"`, `(1e14, 9) → "100000000000000"`, `(123456789.125, 9) → "123456789.125"`; under `std::setlocale(LC_NUMERIC, "de_DE.UTF-8")` (skipped when unavailable; restored by a scope guard) the same strings.
  - test_number_field.cpp (MonoTestFont, window 400 x 200, a NumberField at the root's top-left):
    - "dragging the field scrubs and a click without dragging starts typing": range 0-100, value 50, step 0, Down, Move +40: `editBegun` once, value 60 (speed 100/400 = 0.25 per unit), `valueChanged` per Move; Up: `editEnded(true)` once, not focused; a click: focused, all selected.
    - "Shift scrubs ten times faster and Alt ten times slower".
    - "Escape during a scrub restores the start value": `valueChanged(50)`, `editEnded(false)`.
    - "a typed expression commits on Enter as one session": type `"2*21"`, Enter: value 42, `editBegun`, `valueChanged(42)`, `editEnded(true)` once each.
    - "a typed entry that does not evaluate reverts and emits nothing".
    - "Escape reverts an uncommitted entry and then bubbles" (first Escape consumed, the text is the formatted value; the second reaches a parent recording keys).
    - "integer fields round and stay within plus or minus 2^53" (`setInteger(true)`; `setValue(2.6)` → 3; `setValue(1e300)` → 2^53).
    - "step snaps from the minimum" (range 1-10, step 2: `setValue(4.2)` → 5).
    - "Up and Down step and each press is one session".
    - "a mixed field shows the dash placeholder and setValue clears mixed".
    - "a mixed field commits a typed value equal to its value and an empty entry stays mixed" (value 5, mixed: typing 5 and Enter is one session and clears mixed; on another mixed field, Enter on an empty entry emits nothing and the text stays empty with the dash).
    - "setValue keeps a typed entry in progress" (focused, typed `"7"`, `setValue(3)`: the text is still `"7"`; Enter commits 7 as one session).
    - "setText applies an expression and ignores garbage".
    - "the fill part follows the value's fraction" (range 0-10, value 2.5: the fill rect is a quarter of the text box).
    - "a DragLabel scrubs its target and a click focuses it" (cursor `ResizeH`; no `editBegun` before the drag passes `kDragThreshold`; Move +8 with step 1 → +2; a click emits no session signal).
    - "Escape during a DragLabel scrub restores the target and ends uncommitted" (`valueChanged(start)`, `editEnded(false)` once, Escape consumed).
    - "a throwing valueChanged handler during a scrub propagates and the release still ends the session once" (`CHECK_THROWS` from the Move; `editing()` still true; the Up: `editEnded(true)` once).
    - "hiding a NumberField mid-scrub ends the session from afterLayout" (`setVisible(false)` mid-drag: no signal inside the capture purge; after `update(0)` the value reached is kept and `editEnded(true)` arrived once).
    - "a horizontal touch drag scrubs and a vertical one scrolls the enclosing area" (the field in a ScrollArea taller than its viewport).
    - "removing a NumberField from valueChanged during a scrub is safe" (ASan; CHECK the parent has no children after `update(0)`; no `editEnded` after the removal).
    - "a DragLabel whose target was destroyed does nothing".
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `parseDecimal` and no `widgetbox/number_field.hpp`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_number.cpp,*test_number_field.cpp,*test_text_field.cpp,*test_theme_parse.cpp,*test_dock_layout.cpp,*test_theme_file_examples.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_number.cpp,*test_number_field.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): locale-free number parsing, expressions and formatting; NumberField with scrubbing; DragLabel`

---

### Task 5: The editable ComboBox

**Files:**
- Create: `include/widgetbox/combo_box.hpp`, `src/core/combo_box.cpp`, `tests/core/test_combo_box.cpp`
- Modify: `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`, `include/widgetbox/widgets.hpp` (Dropdown's "an editable ComboBox is Layer 2" now names ComboBox), `include/widgetbox/item_view.hpp` and `src/core/item_view.cpp` (press focus through `focusOnPress()`; `rowsActive()`)
- Test: `tests/core/test_item_view_input.cpp`

**Interfaces:**
- Consumes: Task 3 (`reservedInsets`), `TextField` (`changed`, `setText`, `handleEvent`, `focusChanged`), `Popup` (`open`, `setMatchAnchorWidth`, `close`), `ListView`, `StringListModel`, `ItemView::setCurrent`/`scrollToIndex`/`setSelection`, ItemView's press focus (item_view.cpp's `focus()` calls in the press, tap and long-press paths) and its "inactive" row tag, `Widget::focusOnPress`, Dropdown's lifetime pattern (`windowChanged`, `ScopedConnection` on the popup's `destroyed`).
- Produces (combo_box.hpp):
  - `enum class ComboFilter { ShowAll, Prefix, Contains };`
  - `class ComboBox : public TextField`: `explicit ComboBox(std::vector<std::string> items = {}, std::string text = {});` `~ComboBox() override;` `ComboBox& setItems(std::vector<std::string>)` (an open list refilters), `const std::vector<std::string>& items() const`, `ComboBox& setFilter(ComboFilter)`, `ComboFilter filter() const`, `ComboBox& setCustomTextAllowed(bool)` (default true), `bool customTextAllowed() const`, `int currentIndex() const` (the item equal to the text, else -1), `ComboBox& setCurrentIndex(int)` (sets the text; -1 clears it; emits nothing), `void open()` (unfiltered), `void close()`, `bool isOpen() const`, `std::vector<int> shownItems() const` (the open list's item indices, in order), `std::optional<int> highlighted() const` (an item index, not a row); `Signal<int> itemChosen; Signal<const std::string&> committed;` with `onItemChosen`, `onCommit`; re-declares `setTooltip`, `setPlaceholder`, `onChange`, `onSubmit`, and `ComboBox& setText(std::string)` (emits nothing; the new commit baseline, as `setCurrentIndex`); `static constexpr std::size_t kMaxVisibleRows = 10; static constexpr float kArrowWidth = 24;` typeName `"ComboBox"`, `Role::Dropdown`, `styleParts()` `{"selection", "placeholder", "arrow"}`. Behaviour per Decisions "ComboBox".
  - internal `detail::ComboList : public ListView` (typeName `"ComboList"`, rows `"ListRow"`, `focusOnPress()` false, `rowsActive()` true).
- Produces (item_view.hpp): `protected: virtual bool rowsActive() const;` (default: focus is within the view; false tags the rows "inactive"); ItemView's press, tap and long-press paths focus the view only when `focusOnPress()` is true (documented).
- Built-in rules (and widgets.wbtheme, triples `{"ComboBox", "", ""}`, `{"ComboBox", "", "selection"}`, `{"ComboBox", "", "placeholder"}`, `{"ComboBox", "", "arrow"}`, `{"ComboList", "", ""}`): ComboBox through the TextField loop; `ComboBox::arrow {foreground textMuted}`; `ComboList {background transparent}` (the popup draws the card).

- [ ] **Step 1: Write the failing tests** (`test_combo_box.cpp`; items `{"Default", "Enemy", "Player", "UI", "Water"}`):
  - "typing filters the list by substring and Down highlights the first match": type `"e"`: `isOpen()`, `highlighted()` empty, `shownItems() == {0, 1, 2, 4}` (Default, Enemy, Player, Water; ASCII case-insensitive "E"), Down: `highlighted() == 0`; the highlighted row has no "inactive" tag.
  - "Prefix filters by the start of each item".
  - "Enter chooses the highlighted item": text `"Enemy"`, `itemChosen(1)` then `committed("Enemy")`, list closed, focus still in the field.
  - "a click on a row chooses it and focus stays in the field" (`hasFocus()` true throughout; no `blurred`).
  - "Escape closes the list first and then bubbles".
  - "typed text commits on blur once and only when it changed".
  - "with custom text refused a non-item commit reverts" (`setCustomTextAllowed(false)`, last committed "UI", type "Foo", Tab away: text "UI", no `committed`).
  - "Alt+Down and a click on the arrow open the unfiltered list".
  - "the list scrolls past ten rows and keeps the highlight visible" (30 items: the popup is 10 rows high; Down 15 times, the first opening the list on row 0: row 14 highlighted and inside the viewport).
  - "currentIndex follows the text" (and opening with Down highlights the current item's row).
  - "text set from code is the commit baseline" (`setText("UI")` then blur: no `committed`).
  - "a press on a list row leaves focus where it was" (test_item_view_input.cpp: a ListView subclass with `focusOnPress()` false; the focused TextField keeps focus through a click, a tap and a long press).
  - "removing the ComboBox from itemChosen with its list open is safe" (ASan; CHECK the overlay holds no open popup).
  - "the list moves with the ComboBox to another window" (Dropdown's pattern).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `widgetbox/combo_box.hpp`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_combo_box.cpp,*test_dropdown.cpp,*test_list_view.cpp,*test_item_view_input.cpp,*test_theme_file_examples.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_combo_box.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): editable ComboBox with a filtered list that never takes focus`

---

### Task 6: Colours: ColorF, HSV and hex, gradient fills, ColorPicker and ColorButton

**Files:**
- Create: `include/widgetbox/color_picker.hpp`, `src/core/color_picker.cpp`, `tests/core/test_color_picker.cpp`
- Modify: `include/widgetbox/color.hpp`, `src/core/color.cpp`, `include/widgetbox/painter.hpp`, `src/core/painter.cpp`, `include/widgetbox/popup.hpp` and `src/core/popup.cpp` (`dismissByKey`), `src/core/focus.cpp` (the dismiss-input path calls it), `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`
- Test: `tests/core/test_painter.cpp`, `tests/core/test_popup.cpp`

**Interfaces:**
- Consumes: Task 4 (`NumberField`, `DragLabel`, their sessions), `TextField`, `Dropdown`, `Popup` (and Window's dismiss-input path, focus.cpp), `Button`, `Painter::fillRect`/`addVertex`, `Slider`'s capture pattern, `captureDropped` (the area and strips keep the colour reached; the owed `editEnded(true)` from `afterLayout()`).
- Produces (color.hpp): `struct ColorF { float r = 0, g = 0, b = 0, a = 1; static ColorF from(Color c); Color toColor() const; friend bool operator==(const ColorF&, const ColorF&) = default; };`.
- Produces (painter.hpp): `void fillGradient(Rect r, Color topLeft, Color topRight, Color bottomLeft, Color bottomRight);` (documented as linear across each of its two triangles, exact when two adjacent corners are equal).
- Produces (popup.hpp): `protected: virtual void dismissByKey();` (default `close()`); the window's Escape, Back and gamepad-B dismissal of the topmost dismissible popup calls it instead of `close()`. Light dismiss by a press outside still calls `close()`.
- Produces (color_picker.hpp):
  - `struct Hsv { float h = 0, s = 0, v = 0; };` `Hsv toHsv(ColorF c);` `ColorF fromHsv(Hsv hsv, float alpha = 1);` `std::optional<ColorF> parseHexColor(std::string_view text);` `std::string formatHexColor(ColorF c, bool withAlpha);`
  - `class ColorPicker : public Widget`: `ColorPicker();` `ColorPicker& setColor(ColorF)` (emits nothing; keeps the hue for greys), `ColorF color() const`, `ColorPicker& setAlphaEnabled(bool)` (default true), `bool alphaEnabled() const`, `ColorPicker& setHdr(bool)` (default false), `bool hdr() const`, `ColorPicker& setOriginal(ColorF)` (the "old" preview), `ColorPicker& setSwatches(std::vector<ColorF>)`, `float hue() const`, `Rect areaRect() const`, `Rect hueRect() const`, `Rect alphaRect() const` (window units, as last arranged; for tests and hosts' overlays); `Signal<> editBegun; Signal<ColorF> colorChanged; Signal<bool> editEnded;` with `onEditBegun`, `onColorChanged`, `onEditEnded`; `setTooltip` re-declared; typeName `"ColorPicker"`, `Role::Generic`, `styleParts()` `{"preview", "checker"}`.
  - `class ColorButton : public Widget`: `explicit ColorButton(ColorF c = {});` `~ColorButton() override;` `ColorButton& setColor(ColorF)`, `ColorF color() const`, `ColorButton& setAlphaEnabled(bool)`, `ColorButton& setHdr(bool)`, `ColorButton& setMixed(bool)`, `bool mixed() const`, `void open()`, `void close(bool commit)`, `bool isOpen() const`, `ColorPicker* picker() const` (null until first open); the same three signals and helpers; `setTooltip` re-declared; typeName `"ColorButton"`, `Role::Button`, focusable, `styleParts()` `{"swatch", "checker"}`; measures {40, 22} plus the padding. Behaviour per Decisions "ColorButton".
  - internal `detail::ColorArea` (typeName `"ColorArea"`, parts `{"marker"}`) and `detail::ColorStrip` (typeName `"ColorStrip"`, tags `hue` and `alpha`, parts `{"thumb", "checker"}`).
- Built-in rules (and widgets.wbtheme, triples `{"ColorPicker", "", "preview"}`, `{"ColorPicker", "", "checker"}`, `{"ColorArea", "", ""}`, `{"ColorArea", "", "marker"}`, `{"ColorStrip", "", ""}`, `{"ColorStrip", "", "thumb"}`, `{"ColorStrip", "", "checker"}`, `{"ColorButton", "", ""}`, `{"ColorButton", "", "swatch"}`, `{"ColorButton", "", "checker"}`):
  - `ColorPicker::preview {border border, borderWidth 1, radius radiusSm}`; `ColorPicker::checker {background surfaceRaised, foreground border}` (the checkerboard's light and dark squares, 6 units each; the same for the other `checker` parts)
  - `ColorArea {border border, borderWidth 1, radius radiusSm, focusRing {focusRing, 2, 0}}`; `ColorArea::marker {border white, borderWidth 2, radius 6, shadow elevation1}` (a 12-unit ring)
  - `ColorStrip {border border, borderWidth 1, radius radiusSm, focusRing {focusRing, 2, 0}}`; `ColorStrip::thumb {background white, border border, borderWidth 1, radius 2, shadow elevation1}`; `ColorStrip::checker {background surfaceRaised, foreground border}`
  - `ColorButton` takes Button's base, hover, pressed and disabled rules with `padding {3, 3, 3, 3}`; `ColorButton::swatch {border border, borderWidth 1, radius radiusSm}`; `ColorButton::checker {background surfaceRaised, foreground border}`

- [ ] **Step 1: Write the failing tests:**
  - test_painter.cpp: "fillGradient emits one quad with a colour per corner" (4 vertices whose packed colours are the corners' in order; a degenerate rect emits nothing).
  - test_popup.cpp: "a key dismissal goes through dismissByKey and a press outside does not" (a Popup subclass recording calls: Escape → `dismissByKey` once; a press outside → `closed` without it; the default still closes).
  - test_color_picker.cpp:
    - "toHsv and fromHsv round-trip the primaries and greys" (red → {0, 1, 1}; {0.5, 0.5, 0.5} → s 0; every 8-bit colour of a 17-step grid round-trips within 1/255).
    - "parseHexColor reads every form and formatHexColor writes upper case" (`"#f80"` → {1, 0.533, 0}; `"336699cc"` → a 0.8; `"#12345"` → nullopt; format of {1, 0.5, 0, 1} → `"#FF8000"`).
    - "a press in the area sets saturation and value and drags as one session" (top-right → s 1 v 1; a drag to the bottom-left → v 0; `editBegun` once, `editEnded(true)` once at the release).
    - "dragging the value to zero keeps the hue" (hue 120 survives a drag through black and back).
    - "the hue strip and the alpha strip set hue and alpha".
    - "the colour area and strips move with the arrow keys" (area focused: Right raises s by 0.01, Shift+Right by 0.1; each press one session).
    - "typing a hex value applies it as one session and a bad one reverts".
    - "the RGB fields edit the channels and HSV mode shows H S V" (switch the mode Dropdown: the fields' DragLabels read H, S, V; the fields have no prefix).
    - "HDR keeps components above one through the intensity field" (`setHdr(true)`, colour {4, 2, 1}: intensity 2, area shows {1, 0.5, 0.25}).
    - "a click on the old preview restores the original".
    - "ColorButton opens a picker below and Escape restores the colour" (`colorChanged` with the original, `editEnded(false)`).
    - "a click outside commits the ColorButton's edit".
    - "opening and closing a ColorButton without a change emits nothing" (Escape, a click outside and the button again: no `editBegun`, `colorChanged` or `editEnded`).
    - "Escape while typing in the picker's hex field cancels the whole popup edit" (a colour dragged, then hex text typed: Escape restores the colour at open, `editEnded(false)` once).
    - "a ColorButton popup in a small window stays inside it" (window 200 x 150: the popup's rect inside `contentRect()`).
    - "a mixed ColorButton draws the hatch until a colour is set".
    - "removing a ColorButton while its popup is open is safe" (ASan; CHECK no open popup in the overlay).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `wb::ColorF`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_color_picker.cpp,*test_painter.cpp,*test_popup.cpp,*test_number_field.cpp,*test_theme_file_examples.cpp"`, the whole suite, `cmake --build build-clang` (exit 0) and `ctest --test-dir build-clang -R sdl3` (the renderer draws the new quads), `build-text-asan/tests/widgetbox_core_tests -sf="*test_color_picker.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): ColorF, HSV and hex helpers, gradient fills, ColorPicker and ColorButton`

---

### Task 7: Movable and resizable dialogs

**Files:**
- Modify: `include/widgetbox/dialog.hpp`, `src/core/dialog.cpp`, `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`
- Test: `tests/core/test_dialog.cpp`

**Interfaces:**
- Consumes: `Dialog` (`card_`, `titleH_`, `cardRect`, `arrange`, `windowChanged`), `Widget::cancelPointerGesture`, `captureDropped`, `cursor()`/`refreshCursor`, `requestAfterLayout`, the 2c-1 cursors `ResizeNWSE`/`ResizeNESW`.
- Produces (dialog.hpp): `Dialog& setMovable(bool)`, `bool movable() const`, `Dialog& setResizable(bool)`, `bool resizable() const`, `Dialog& setCardSize(std::optional<Size>)`, `void resetPlacement()`; `static constexpr float kResizeZone = 6, kTouchResizeZone = 12, kKeepVisible = 32; static constexpr Size kMinCardSize{240, 160};`; `styleParts()` `{"card", "title", "grip"}`; per Decisions "Movable and resizable dialogs". The Layout paragraph gains the explicit size and the moved offset.
- Built-in rule (and widgets.wbtheme, triple `{"Dialog", "", "grip"}`): `Dialog::grip {foreground textMuted}`.

- [ ] **Step 1: Write the failing tests** (test_dialog.cpp; window 800 x 600, a movable, resizable dialog with a 300 x 200 Panel):
  - "dragging a movable dialog's title moves the card": a press on the title and a Move of (+100, +50): `cardRect()` moved by exactly that; the cursor over the title is `Move`.
  - "Escape during a move or resize restores the card and keeps the dialog open" (`isOpen()`, no `finished`).
  - "dragging the bottom-right corner resizes the card" (cursor `ResizeNWSE`; +60, +40 → the card that much larger; the content re-laid out inside it).
  - "a resizable dialog never leaves the window and never shrinks below its minimum" (drag the title to (-1000, -1000): 32 units of the title inside; shrink by -1000: 240 x 160; the window shrunk to 400 x 300: the card inside it after `update(0)`).
  - "a touch drag on the card's edge resizes within the touch zone" (10 units outside the edge, inside 12).
  - "the moved card keeps its place across close and open and resetPlacement centres it".
  - "a dialog that is neither movable nor resizable ignores title drags" (existing behaviour; `cardRect()` unchanged).
  - "a dropped capture during a move keeps the card where it was dragged" (a modal pushed above mid-drag drops the capture: the card keeps the moved rect, no signal inside the purge).
  - "removing the dialog during a resize drops the capture and restores the cursor" (ASan; a Context timer removes it mid-drag: `finished(Rejected)` once, no capture left, the cursor is the hovered widget's).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `Dialog::setMovable`.
- [ ] **Step 3: Implement** as specified, plus the rule in all three places.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_dialog.cpp,*test_theme_file_examples.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_dialog.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): movable and resizable dialogs`

---

### Task 8: Paths, with Windows rules, and theme-root confinement through them

**Files:**
- Create: `include/widgetbox/path.hpp`, `src/core/path.cpp`, `tests/core/test_path.cpp`
- Modify: `src/core/theme_parse.cpp` (`insideRoot` → `isPathWithin`), `include/widgetbox/theme_file.hpp` (`ThemeParseOptions::pathStyle`; the root paragraphs), `src/core/theme_file.cpp` (passes the style through), `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`
- Test: `tests/core/test_theme_parse.cpp`

**Interfaces:**
- Consumes: theme_parse.cpp's `normalisePath`/`insideRoot` (kept only as far as `joinThemePath` needs).
- Produces (path.hpp): `enum class PathStyle { Posix, Windows };` `PathStyle nativePathStyle();` `std::string normalizePath(std::string_view path, PathStyle style);` `std::string joinPath(std::string_view dir, std::string_view name, PathStyle style);` (an absolute `name` replaces `dir`) `std::string parentPath(std::string_view path, PathStyle style);` `std::string_view fileName(std::string_view path, PathStyle style);` `std::string_view fileExtension(std::string_view name);` `bool isAbsolutePath(std::string_view path, PathStyle style);` `bool pathsEqual(std::string_view a, std::string_view b, PathStyle style);` `bool isPathWithin(std::string_view root, std::string_view path, PathStyle style);` `bool matchesFilePattern(std::string_view name, std::string_view pattern);` per Decisions "Paths".
- Produces (theme_file.hpp): `ThemeParseOptions::pathStyle` (default `nativePathStyle()`), used by the root check; the `root` paragraph keeps its relative-root contract ("" is the current directory) and names the style.

- [ ] **Step 1: Write the failing tests:**
  - test_path.cpp:
    - "normalizePath resolves dot segments and keeps the root" (Posix `"/a/./b/../c"` → `"/a/c"`, `"/../x"` → `"/x"`, `"a/../../b"` → `"../b"`; Windows `"C:/a\\b/.."` → `"C:\\a"`, `"\\\\srv\\share\\..\\x"` → `"\\\\srv\\share\\x"`).
    - "parentPath stops at the root and keeps a UNC share" (`"/"` → `"/"`, `"C:\\"` → `"C:\\"`, `"\\\\srv\\share\\d"` → `"\\\\srv\\share"`).
    - "joinPath, fileName and fileExtension" (`fileExtension(".profile")` empty, `("a.tar.gz")` → `".gz"`).
    - "isPathWithin compares case-insensitively under Windows rules only" (`C:\\Root` contains `c:\\root\\X` under Windows, `/Root` does not contain `/root/x` under Posix).
    - "isPathWithin refuses dot-dot with trailing dots or spaces under Windows rules" (`C:\\Root\\.. \\x`, `C:\\Root\\...\\x`, `C:\\Root\\a.\\..\\..\\x` → false; `C:\\Root\\a. \\x` → true, `a. ` read as `a`).
    - "isPathWithin refuses device names and streams under Windows rules" (`C:\\Root\\nul.txt`, `C:\\Root\\COM1`, `C:\\Root\\a:b`, `C:\\Root\\PROGRA~1\\x` → false).
    - "matchesFilePattern matches star and question mark case-insensitively" (`"SHOT.PNG"` and `"*.png"`; `"a1.txt"` and `"a?.txt"`; `"ab.txt"` and `"a?b*"` false).
    - "a 4000-byte name and a 2000-segment path normalise without recursion" (a single 4000-byte segment and a path of 2000 two-byte segments, each normalised iteratively to the expected string: doubled separators collapsed).
    - "isPathWithin keeps relative-root semantics in both styles" ("" contains `"a/b"` but not `"../a"` or `"/a"`; relative `"t"` does not contain `"/t/x"`; under Posix `"C:/themes"` does not contain `"C:\\themes\\x.wbtheme"`).
  - test_theme_parse.cpp: in the existing "a root compares normalised paths: absolute roots, drives and dot segments", the two drive-letter lines pin `pathStyle = PathStyle::Windows`, and a Posix line checks that `C:/themes` is a relative root there; new: "a theme root under Windows rules refuses a trailing-dot escape and accepts another case" (`pathStyle = PathStyle::Windows`, root `C:\\themes`, import `C:\\THEMES\\a.wbtheme` read, `C:\\themes\\.. \\x.wbtheme` refused with "outside the theme root").
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `widgetbox/path.hpp`.
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_path.cpp,*test_theme_parse.cpp,*test_theme_file.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_path.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): lexical path helpers with Windows rules; theme roots confined through them`

---

### Task 9: The FileSystem adapter, MemoryFileSystem and the SDL3 desktop file system

**Files:**
- Create: `include/widgetbox/file_system.hpp`, `src/core/file_system.cpp`, `tests/core/test_file_system.cpp`, `src/sdl3/file_system.cpp`, `tests/sdl3/test_file_system.cpp`
- Modify: `include/widgetbox/sdl3.hpp`, `src/sdl3/CMakeLists.txt`, `include/widgetbox/app.hpp`, `src/sdl3/app.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Task 8 (`PathStyle`, `normalizePath`, `joinPath`, `parentPath`, `fileName`), `Context::post`.
- Produces (file_system.hpp):
  - `enum class FileKind { File, Directory, Other };` `struct FileInfo { std::string name; FileKind kind = FileKind::File; std::uint64_t size = 0; std::optional<std::int64_t> modified{}; bool hidden = false; };` `struct DirectoryListing { bool ok = false; std::string error{}; std::vector<FileInfo> entries{}; };` `struct FilePlace { std::string label; std::string path; };` `struct FileFilter { std::string name; std::vector<std::string> patterns; };`
  - `enum class FileDialogMode { Open, OpenMultiple, Save, SelectFolder };` `struct FileDialogOptions { std::string title{}; FileDialogMode mode = FileDialogMode::Open; std::string startDirectory{}; std::string defaultName{}; std::vector<FileFilter> filters{}; std::size_t filterIndex = 0; std::string defaultExtension{}; bool confirmOverwrite = true; bool showHidden = false; std::optional<Icon> folderIcon{}, fileIcon{}; };` `struct FileDialogResult { bool accepted = false; std::vector<std::string> paths{}; std::size_t filterIndex = 0; std::string directory{}; };`
  - `class FileSystem` per Decisions: `virtual ~FileSystem() = default;` `virtual PathStyle pathStyle() const { return PathStyle::Posix; }` `virtual std::vector<FilePlace> places() { return {}; }` `virtual std::optional<FileInfo> stat(std::string_view path) = 0;` `virtual void listDirectory(std::string_view path, std::function<void(DirectoryListing)> done) = 0;` `virtual bool makeDirectory(std::string_view path) { return false; }` `virtual std::string formatTime(std::int64_t unixSeconds) const;` `virtual bool showSystemPicker(const FileDialogOptions& options, std::function<void(const FileDialogResult&)> done) { return false; }`
  - `class MemoryFileSystem : public FileSystem`: `MemoryFileSystem& addDirectory(std::string_view path)` (creates parents), `MemoryFileSystem& addFile(std::string_view path, std::uint64_t size = 0, std::optional<std::int64_t> modified = std::nullopt)`, `bool remove(std::string_view path)`, `MemoryFileSystem& setListError(std::string_view path, std::string message)` (empty clears), `MemoryFileSystem& setDeferred(Context* ctx)`, `MemoryFileSystem& setPlaces(std::vector<FilePlace>)`, `std::size_t listCount() const`; `makeDirectory` works; `stat` of a missing path is nullopt, and listing one fails with "No such folder: <path>".
  - file_system.hpp includes `widgetbox/command.hpp` (`Icon`, for `folderIcon` and `fileIcon`).
- Produces (sdl3.hpp): `class FileSystem final : public wb::FileSystem` in `wb::sdl3` per Decisions (public constructor, no options).
- Produces (app.hpp): `std::shared_ptr<wb::FileSystem> App::fileSystem();` (one `sdl3::FileSystem`, created on first call).

- [ ] **Step 1: Write the failing tests:**
  - test_file_system.cpp:
    - "MemoryFileSystem lists a folder's entries with kinds and sizes" (`/assets/tex/a.png` 1024, `/assets/b.txt`: listing `/assets` is ok with `tex` (Directory) and `b.txt` (File, 0); names only, no paths).
    - "listing a missing folder or one with an error fails with a message" (`ok` false, `error == "No such folder: /nope"`; `setListError`'s message; `stat("/nope")` is nullopt).
    - "a deferred listing answers on a later update" (`setDeferred(&ctx)`: `done` not called before `listDirectory` returns; called once by `ctx.update(0)`).
    - "makeDirectory creates a folder and refuses an existing file".
    - "formatTime writes UTC by integer arithmetic" (`0` → `"1970-01-01 00:00"`, `951782400` → `"2000-02-29 00:00"`, `-86400` → `"1969-12-31 00:00"`).
    - "the default system picker hook declines".
  - tests/sdl3/test_file_system.cpp (offscreen, as every SDL test; a temporary folder beside the test binary, under `SDL_GetBasePath()`, removed at the end in a scope guard that enumerates and removes its children before the folder, through SDL (`SDL_RemovePath` is not recursive; never `std::filesystem`); nothing is written to the user's folders):
    - "the SDL file system lists files and folders with sizes and times" (a 3-byte file and a folder created with `SDL_CreateDirectory`/`SDL_SaveFile`: kinds, size 3, `modified` set, in whole seconds of the file's `SDL_GetPathInfo` time floored).
    - "stat answers a file, a folder and a missing path".
    - "places include the home folder and a root" (`places()` non-empty; a place whose path `stat`s as a directory).
    - "listing a file or a missing folder fails with SDL's message".
    - "makeDirectory creates a folder".
    - "App::fileSystem returns one shared instance".
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `widgetbox/file_system.hpp`.
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_file_system.cpp,*test_path.cpp"`, the whole suite, `cmake --build build-clang` (exit 0) and `ctest --test-dir build-clang -R sdl3 --output-on-failure`, `cmake --build build-asan-sdl3` (exit 0) and `ctest --test-dir build-asan-sdl3 -R sdl3`.
- [ ] **Step 5: Commit.** `feat: the FileSystem adapter with an in-memory implementation in core and a desktop one in the SDL3 module`

---

### Task 10: File open, save and folder dialogs

**Files:**
- Create: `include/widgetbox/file_dialog.hpp`, `src/core/file_dialog.cpp`, `tests/core/test_file_dialog.cpp`
- Modify: `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Task 9 (`FileSystem`, `FileDialogOptions`, `FileDialogResult`, `DirectoryListing`, `MemoryFileSystem`), Task 8 (paths, `matchesFilePattern`), Task 7 (`setMovable`, `setResizable`, `setCardSize`), Task 5 (`ComboBox`), `Dialog` (`open`, `close`, `addButton`, `finished`), `showMessage`, `Splitter`, `ListView` + `StringListModel`, `TableView` (`setColumns`, `TableColumn::less`, `setSort`, `sortOrder` (a descending sort calls `less(b, a)`), `onActivated`, `onSelectionChanged`), `naturalLess`, `Dropdown`, `Checkbox`, `Button`, `TextField`.
- Produces (file_dialog.hpp):
  - `class FileDialog : public Dialog`: `FileDialog(std::shared_ptr<FileSystem> fs, FileDialogOptions options);` `void navigate(std::string_view directory)` (asynchronous; ignored while closed), `const std::string& directory() const` (the folder shown), `bool loading() const`, `bool back()`, `bool forward()`, `bool up()`, `const std::vector<FileInfo>& entries() const` (shown, filtered, in display order), `TableView& table()`, `ComboBox& nameField()`, `TextField& pathField()`, `Dropdown& filterBox()`, `const std::string& errorText() const`, `void acceptCurrent()` (what the default button does); `Signal<const FileDialogResult&> resultReady;` with `onResultReady`; re-declares `setTooltip` and `onFinished` returning `FileDialog&`; typeName stays `"Dialog"` (the dialog sets no tag, so hosts can tag it). Behaviour per Decisions "File dialogs".
  - `FileDialog* openFileDialog(Window& window, std::shared_ptr<FileSystem> fs, FileDialogOptions options, std::function<void(const FileDialogResult&)> done);` (builds it in the window's overlay and opens it; null when `fs->showSystemPicker` took the request; `done` runs once, after `finished`; the dialog then removes itself, deferred).
- Built-in rule (and widgets.wbtheme, triple `{"Label", "file-error", ""}`): `Label.file-error {foreground danger}`.

- [ ] **Step 1: Write the failing tests** (`test_file_dialog.cpp`; window 1000 x 700; a MemoryFileSystem: `/home/u/` with folders `art`, `code`, files `notes.txt` 12, `Shot10.PNG` 2048, `shot2.png` 512, `.hidden`):
  - "the dialog lists folders first then files in natural order and hides dot files" (`entries()` names `{"art", "code", "notes.txt", "shot2.png", "Shot10.PNG"}`).
  - "sorting by Name descending keeps folders first" (a second header click on Name: `{"code", "art", "Shot10.PNG", "shot2.png", "notes.txt"}`).
  - "a filter hides files that do not match and never folders" (filter `{"Images", {"*.png"}}`: `{"art", "code", "shot2.png", "Shot10.PNG"}`).
  - "double-clicking a folder enters it and Back, Forward and Up navigate" (`directory()` follows; Alt+Left and Alt+Right too).
  - "opening a file returns its absolute path" (double-click `notes.txt`: `done` once with `accepted`, `paths == {"/home/u/notes.txt"}`, `directory == "/home/u"`; the dialog is gone after `update(0)`).
  - "OpenMultiple returns every selected file" (Shift-click two rows: the name field reads `"notes.txt" "shot2.png"`; Open returns both in view order).
  - "Save appends the default extension and asks before replacing" (name `notes`, `defaultExtension = ".txt"`: a `showMessage` dialog opens; "Replace" returns `/home/u/notes.txt`; "Cancel" keeps the file dialog open).
  - "SelectFolder returns the selected folder or the current one".
  - "a path typed into the path field that cannot be listed shows the error and keeps the folder" (`/nope`: `stat` answers nullopt, the listing fails, `errorText() == "No such folder: /nope"`, `directory() == "/home/u"`; a typed `/home/u/notes.txt` in Open mode accepts it).
  - "a deferred listing shows loading and the newest answer wins" (`setDeferred(&ctx)`; navigate to `art` then at once to `code`; after `update(0)`: `directory() == "/home/u/code"`, the `art` answer ignored).
  - "a listing that answers after the dialog closed is ignored" (deferred; Cancel before `update(0)`: `done` once with `accepted` false; no crash under ASan).
  - "the name field completes from the listed names" (type `sh`: the ComboBox's shown items are the two shots).
  - "New Folder creates a folder and selects it" (Save mode; `makeDirectory` called with `/home/u/New Folder`, its row selected after the re-listing; a second press makes `/home/u/New Folder 2`; a refused `makeDirectory` shows "Cannot create folder" in the status label).
  - "the file dialog is operable from the keyboard" (Tab reaches the table; Down, Enter enters `art`; Backspace goes up; Escape closes with `accepted` false).
  - "the file dialog fits a 400 by 300 window" (the card at 90 %, the OK button's `visibleBounds()` non-empty).
  - "a system picker that takes the request draws no dialog" (a MemoryFileSystem subclass whose `showSystemPicker` returns true: `openFileDialog` returns null, the overlay holds no Dialog).
  - "closing the dialog from its done callback is safe" and "removing the window's root during a listing is safe" (ASan).
  - "a folder of 100000 files lists and sorts with a bounded number of comparisons" (counted: the comparator runs at most 4 x n log2 n times; only the rows in view are bound).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `widgetbox/file_dialog.hpp`.
- [ ] **Step 3: Implement** as specified, plus the rule in all three places.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_file_dialog.cpp,*test_dialog.cpp,*test_combo_box.cpp,*test_table_sort.cpp,*test_theme_file_examples.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_file_dialog.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): WidgetBox-drawn file open, save and folder dialogs over the FileSystem adapter`

---

### Task 11: The editor shell's fields and file dialogs; docs, dispositions, CI

**Files:**
- Create: `docs/guides/editing-widgets.md`
- Modify: `examples/editor_shell/main.cpp`, `examples/theme_switcher/main.cpp`, `examples/CMakeLists.txt` (the example comments), `tests/mobile/smoke_app.cpp`, `README.md`, `docs/guides/theming.md`, `docs/superpowers/notes/2026-10-21-layer1a-followups.md`

**Interfaces:**
- Consumes: everything above; no new library API (a missing one is a gap in an earlier task: fix it there).
- The editor shell: the Inspector gains a "Transform" form (Position X, Y, Z as `NumberField`s with prefixes, a Rotation `NumberField` with a `DragLabel`, a Tint `ColorButton`, a Layer `ComboBox` of {"Default", "Enemy", "Player", "UI", "Water"}, a password-masked "API key" field, an indeterminate "Static" Checkbox); File's Open becomes Open... and File gains Save As..., both through `openFileDialog(win, app.fileSystem(), ...)` with filters ("Scenes" `*.scene`, "All files"), a toast naming the result. 2d-2 replaces the form with the property grid. The theme switcher shows one of each new widget (NumberField, DragLabel, ComboBox, ColorButton, indeterminate Checkbox and ProgressBar, vertical Slider) so the theme files style them.
- The smoke run (`WIDGETBOX_APP_SMOKE_ITERATIONS=3`; a `MemoryFileSystem` in place of the app's, so it never lists the user's disk) adds queued real input: drag the Rotation label right by 40 units (the value rose, one `editEnded(true)`), Escape mid-scrub on Position X (restored), click Position Y and type `2*8` Enter (16), type `pl` into Layer, press Down (highlights Player) and Enter (Player), open the Tint popup, press in the colour area's top-right (s 1, v 1), Escape (the tint restored), open File > Open..., double-click a folder, double-click a file (the toast names `/project/scenes/main.scene`), open Save As..., type a name, Enter (the path ends in `.scene`), open Open... and Escape (cancelled), resize the open dialog by its corner (the card grew).
- Mobile smoke: the app gains a NumberField and a ColorButton beside its DockSpace (built and painted on the device; no input is injected for them).

- [ ] **Step 1: Extend the example and its smoke checks.** `cmake --build build-clang` (exit 0); `ctest --test-dir build-clang -R example_editor_shell` fails until they pass.
- [ ] **Step 2: Implement** them, and the theme switcher's and the mobile smoke's widgets.
- [ ] **Step 3: Update the docs and the notes.** README: the Layer 2d-1 widgets and services, the module list (the editor kit in `widgetbox::core`; `widgetbox::editor` retired), release notes (`Widget::tooltipAt` and `TooltipSpot`; `Popup::openNear`; `TreeModel::hasItem`; `TextField::reservedInsets` and `setPassword`; `ThemeParseOptions::pathStyle` and Windows-rule theme roots; `PlatformBackend` unchanged). `docs/guides/editing-widgets.md`: sessions (`editBegun`/`editEnded`), scrubbing and its speeds, number text, the ComboBox's filters and commit rules, the colour picker's ColorF/HDR model (and that Escape in a ColorButton's popup cancels the whole colour edit, uncommitted sub-field text included), `FileDialogOptions::folderIcon`/`fileIcon`, paths and Windows rules, writing a `FileSystem` (the `listDirectory` contract, `showSystemPicker`), and the file dialog's keys. theming.md section 2's parts table: NumberField (`selection`, `placeholder`, `prefix`, `fill`), DragLabel, ComboBox (`selection`, `placeholder`, `arrow`), ComboList, Checkbox `mixed`, ColorPicker (`preview`, `checker`), ColorArea (`marker`), ColorStrip (`thumb`, `checker`, tags `hue`, `alpha`), ColorButton (`swatch`, `checker`), Dialog `grip`, `Label.file-error`. Notes: in the dispositions table update in place the 2d rows (editable ComboBox; password fields, indeterminate ProgressBar, vertical Slider; Windows root confinement; dialog dragging and resizing; the `widgetbox::editor` row with the retirement ruling) and mark done in place, with the task, the `tooltipAt` item and the TreeModel membership item; record the TreeView incremental index and the non-menu popup above a Menu as still open with this plan's reasons; leave the two 2a-1 UndoStack residuals for 2d-2; add a "From Layer 2d-1" section for anything new. Duplicate no row.
- [ ] **Step 4: Verify.** `grep -nE '(->|\.)(measure|arrange)\(' src/core/*.cpp`: the new containers appear only through the cached forms; `grep -nE 'strtod|stod|to_string\(.*(float|double)|printf.*%f|from_chars|to_chars' src/core/number_detail.hpp src/core/number_field.cpp src/core/color_picker.cpp`: nothing. Then, each after its `cmake --build` exits 0: `ctest --test-dir build --output-on-failure`, `ctest --test-dir build-clang`, `ctest --test-dir build-text-asan`, `ctest --test-dir build-asan-sdl3`, `cmake -DJOB=default -P tools/ci/run.cmake`, `cmake -DJOB=tsan -P tools/ci/run.cmake`, `cmake -DJOB=android -P tools/ci/run.cmake` (the mobile smoke with the new widgets; the only device step).
- [ ] **Step 5: Commit.** `feat(examples): number fields, combo box, colour button and file dialogs in the editor shell; docs and dispositions for Layer 2d-1`

---

## Disposition (2d scope and notes items; shared by 2d-1 and 2d-2)

| Item | Where |
|---|---|
| Numeric drag fields, Unity-style drag on the label (design §6 "2d") | 2d-1 Task 4 (`NumberField`, `DragLabel`) |
| Colour picker (design §6 "2d") | 2d-1 Task 6 (`ColorPicker`, `ColorButton`) |
| Editable ComboBox (design §6 "2d"; notes, spec section 7, 1e-1 finding 18) | 2d-1 Task 5 |
| File dialogs through a `FileSystem` adapter; SDL3 desktop implementation; hosts' virtual or asset file systems (design §6 "2d", "File dialogs") | 2d-1 Tasks 9, 10 (`FileSystem`, `MemoryFileSystem`, `sdl3::FileSystem`, `FileDialog`) |
| File dialogs on phones: a hand-off to the system picker later (design §6) | 2d-1 Task 9 (`FileSystem::showSystemPicker` hook); a picker implementation is Layer 4 |
| Property grid and inspector adapters; multi-object, arrays, nested objects, edit transactions (design §6 "2d", "Inspector contract") | 2d-2 |
| Dragging an asset onto an inspector field (design §2 goal 6) | 2d-2 |
| Per-position `tooltipAt` hook (notes, From Layer 2c-1) | 2d-1 Task 1 (with `Popup::openNear`, the hook 2e's caret pop-ups reuse) |
| TreeModel membership query; tree drag keys of items removed while hidden (notes, 2b-2 accepted limit) | 2d-1 Task 2 (`TreeModel::hasItem`) |
| TreeView incremental row index (notes, 2b-1 residual) | Ruled: not needed by 2d (the file dialog uses a table; hosts batch inserts); stays open, "only if a host streams single inserts" |
| `widgetbox::editor` packaging (notes; default core) | Ruled: core; the reserved target is retired (Decisions, "Packaging") |
| Password fields, indeterminate ProgressBar, vertical Slider (notes, 1e-1 out of scope → 2d) | 2d-1 Task 3 (and an indeterminate Checkbox for mixed booleans) |
| Windows root confinement: case, trailing dots, 8.3 names (notes, 1e-2 final re-review → 2d) | 2d-1 Task 8 (`path.hpp`; ThemeFile roots through `isPathWithin`) |
| Dialog dragging and resizing (notes, 2a-2 out of scope → 2d) | 2d-1 Task 7 |
| A non-menu popup above an open Menu leaves focus null (notes, From Layer 2a, "2d if form widgets are ever embedded in menus") | Ruled: not reached (no 2d widget opens a popup inside a Menu); stays open |
| UndoStack residuals: a removed command keeps its "Undo ..." label; `~State` releases both commands in one try (notes, 2a-1 final review → 2d with the inspector) | 2d-2 (the task that adopts UndoStack) |
| 2e and 2f items (multi-line editing, UAX #9/#14/#29, the code module) | Out of 2d; 2d leaves `Popup::openNear` (anchored pop-ups) and the property grid's editor registry (a multi-line string editor from 2e's `TextEdit`) as their hooks |

---

## Revision log

Preflight rulings (`.superpowers/sdd/2026-10-25-layer2d-editing-widgets/preflight.md`) and final-review fixes are recorded here as they are applied, in the 2b and 2c plans' form ("P1: what changed (where)").

The preflight rulings P1-P31 below come from `.superpowers/sdd/2026-10-25-layer2d-editing-widgets/preflight.md`.

- P1: 2c-2's "Backend compatibility" and "SDL tests and smoke runs use `SDL_VIDEODRIVER=offscreen`" constraints carried verbatim, each with a 2d-1 note (Global Constraints; Task 9's SDL test is offscreen).
- P2: packaging in `widgetbox::core` with `widgetbox::editor` retired confirmed against the overall design §6.1; flagged to the user at the final review (Decisions "Packaging").
- P3: TextField's rules are six (three triples per type); widgets.wbtheme writes NumberField's and ComboBox's out after TextField's (Global Constraints "Theme rules", Task 4 rules).
- P4: elided list rows get a tooltip test in test_list_view.cpp (Task 1 Test, Step 1).
- P5: the indeterminate ProgressBar's timer starts and stops from `setIndeterminate`, `windowChanged` and `afterLayout()`, never from paint or layout; the test checks it resumes when shown again (Decisions "Indeterminate Checkbox and ProgressBar", Task 3).
- P6: one unary sign per operand: `"--5"`, `"+-5"` refused, `"2*-3"` accepted (Decisions "Number text", Task 4 tests).
- P7: `formatDecimal`'s fixed branch lowers the decimals until |v| * 10^d < 2^53, so `llround` never overflows; `(1e14, 9)` and `(123456789.125, 9)` tested (Decisions "Number text", Task 4).
- P8: Review Focus 1 inputs added: 10 000 nested parentheses, `"1e308*10"`, `parseDecimal` under a comma locale, the locale restored by a scope guard (Review Focus 1, Task 4).
- P9: the 1-ulp bound past the exact range is tested against extreme literals, or weakened to "a few ulp" (Decisions "Number text", Task 4).
- P10: a mixed NumberField commits any typed value that evaluates (equal to `value()` included) and keeps the empty mixed display on an entry that does not; new test (Decisions "NumberField", Review Focus 1, Task 4).
- P11: NumberField signals go out after its state is updated; a throwing handler leaves the session open and the release ends it once; new test (Decisions "NumberField" "Signals and exceptions", Review Focus 2, Task 4).
- P12: a dropped capture keeps the value or rect reached and owes `editEnded(true)` from `afterLayout()` (NumberField, DragLabel, colour area and strips, dialog move and resize); tests in Tasks 4 and 7 (Decisions "Scrubbing", Tasks 4, 6, 7).
- P13: DragLabel calls `beginScrub()` (which emits `editBegun`) only past `kDragThreshold`, and Escape ends its scrub with `endScrub(false)`; new test (Decisions "DragLabel", Review Focus 5, Task 4).
- P14: `setValue` keeps a typed entry in progress; `editing()` means only "a session is open"; new test (Decisions "Typing", Task 4).
- P15: ComboBox re-declares `setText` (the new commit baseline, as `setCurrentIndex`); NumberField re-declares `setText` as evaluate-then-`setValue`; tests (Decisions "Typing", "ComboBox", Tasks 4, 5 Interfaces).
- P16: ItemView's press, tap and long-press focus only when `focusOnPress()` is true, so ComboList keeps focus in the field; item_view.hpp/.cpp and test_item_view_input.cpp added to Task 5 (Decisions "ComboBox", File Structure, Task 5).
- P17: ItemView gains `protected virtual bool rowsActive() const`; ComboList answers true so its highlight never draws "inactive" (Decisions "ComboBox", Task 5).
- P18: the filter test expects `{0, 1, 2, 4}` ("Default" contains 'e') and `highlighted() == 0`; `highlighted()` is an item index (Task 5).
- P19: opening the list with Down highlights the current item's row, else row 0; typing highlights nothing; the smoke presses Down before Enter on Layer (Decisions "ComboBox", Tasks 5, 11).
- P20: Popup gains `protected virtual void dismissByKey()`, called by the window's Escape, Back and B dismissal; ColorButton's popup overrides it to cancel; popup.hpp/.cpp, focus.cpp and a test_popup.cpp case added to Task 6 (Decisions "ColorButton", File Structure, Task 6).
- P21: a ColorButton closed with no change emits nothing, and the picker's sub-sessions never end its session; new test (Decisions "ColorButton", Task 6).
- P22: Escape inside a ColorButton's popup cancels the whole colour edit (the window closes the popup first); documented, and tested from the hex field (Decisions "ColorButton", Review Focus 5, Tasks 6, 11).
- P23: `fillGradient` is documented as linear per triangle; the picker draws the area in two layers and the hue strip in six segments (Decisions "Gradient fill", Task 6 Interfaces).
- P24: the channel letters are the DragLabels' text and the fields carry no prefix; the HSV test reads the DragLabels (Decisions "ColorPicker", Task 6).
- P25: `isPathWithin` keeps `insideRoot`'s relative-root semantics; the existing drive-letter theme-root checks pin `PathStyle::Windows`, plus a Posix line and a test_path case (Decisions "Paths", Task 8).
- P26: the long-path test covers a 4000-byte name and a 2000-segment path, no longer "counted" (Review Focus 3, Task 8).
- P27: the out-of-scope text names `FileDialogOptions::folderIcon`/`fileIcon`; file_system.hpp includes command.hpp; the guide names them (Decisions "Out of scope", Tasks 9, 11).
- P28: `sdl3::FileSystem` converts `modify_time` by integer floor division by `SDL_NS_PER_SECOND`; the SDL test's cleanup removes children first, through SDL (Decisions "FileSystem", Task 9).
- P29: `MemoryFileSystem::stat` of a missing path is nullopt; the path field stats first, accepts a file in Open and Save modes, and otherwise navigates, showing the listing's error (Decisions "FileSystem", "File dialogs", Tasks 9, 10).
- P30: folders stay first when sorted descending (the comparators read `sortOrder()` and invert the folder term); new test (Decisions "File dialogs", Task 10).
- P31: FileDialog re-declares `setTooltip` and `onFinished` returning `FileDialog&` (Task 10 Interfaces).

Final review (2026-10-26), one fix wave (7705693):

- F1: a typed channel or hex entry is committed before a press in the colour area or a strip starts its drag; `ColorPicker::edit()` commits through `editNow()` (Task 6).
- F2, F3: step keys are consumed during a scrub, and the field's own press is ignored while a DragLabel scrub owns it (Task 4).
- F4: on phones `sdl3::FileSystem::places()` holds what SDL answers; an app-storage place is Layer 4 (notes, "From Layer 2d-1").
- F7: DragLabel, FileDialog, NumberField and ComboBox re-declare their inherited fluent setters.
- F8: `ColorPicker::editing()` and `ColorButton::editing()`; the guide names ComboBox's `committed`.
- Task-time rulings recorded in the ledger: Windows names are checked both trimmed and literally (Task 8); the file dialog finds its columns by `modelColumn` (Task 10); `MemoryFileSystem::remove` avoids C++23 heterogeneous `erase` for NDK libc++ (Task 11).
