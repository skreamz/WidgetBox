# WidgetBox Layer 1e-1: Theme Model and Standard Widget Set Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Layer 1's full widget list works and is themeable. That is Label, Button, Checkbox, Radio, Slider, ProgressBar, single-line TextField (with IME composition and the caret rectangle), Dropdown, ScrollArea, Image, Panel/Frame, Spacer/Separator and Tooltip. Before the theme-file grammar (1e-2) is written, the theme model it needs is settled: relative state mixes, the focus ring in `Style`, style parts, and re-resolution after a Theme is mutated.

**Architecture:**
- **Theme model:** `StylePatch` gains relative colour mixes, a `FocusRing` and a font family. `Selector`/`Theme::resolve` gain a *part* (`Checkbox::indicator`), so composite widgets are styled without child widgets. Every Theme carries a process-unique generation; widgets re-resolve when it changes.
- **Input:** inside tests honour ancestor clips, and hover is recomputed after layout, hide or disable. Layout containers stop swallowing clicks. A capture can move to an ancestor, which is how ScrollArea's touch pan works. Each `Window` gets an overlay layer that holds `Popup`s (Dropdown lists, tooltips).
- **Text:** `FontProvider::caretStops` (real cluster x positions, trailing spaces and tab stops included) is the single geometry source for TextField. TextField's editing is byte offsets on caret stops. IME composition arrives as a new `TextEditingEvent`, and the caret rectangle goes to `PlatformBackend::setTextInputArea` (SDL: `SDL_SetTextInputArea`).

**Tech Stack:** C++26 mode (common subset), CMake >= 3.30 (4.4 here), Ninja, doctest 2.4.12, SDL 3.4.18, HarfBuzz 14.6.0, FreeType 2.14.3. Compilers: GCC 16.2, Clang 23, NDK r30 (Clang 21).

**Spec:** `docs/superpowers/specs/2026-10-21-widgetbox-design.md`. The sections that apply: §6.4 (callbacks, safe removal during dispatch), §6.5 (scroll containers), §6.6 (an IME/composition-aware text field), §6.7 items 1-2 and 6 (tokens, per-widget and per-state styles, transitions), and §7 Layer 1 (the widget list, and gamepad focus navigation as an input). This is **Layer 1e-1**. **1e-2** (`2026-10-23-layer1e2-theme-files.md`) follows with theme files, hot reload, image decoding and the theme switcher. Scope inputs: the "1e" items in `docs/superpowers/notes/2026-10-21-layer1a-followups.md`, and the 1d plan's text-input disposition row.

## Global Constraints

- C++26 mode (`cxx_std_26`), restricted to what GCC, Clang, MSVC, Apple Clang and NDK Clang all support. None of: static reflection, contracts, `std::execution`, `std::move_only_function`, `#embed`, `std::jthread`/`std::stop_token`, `std::expected`. iOS 15 / Apple availability also rules out floating-point `std::to_chars`/`from_chars`, `std::format`, `std::print`, `std::filesystem`, `std::atomic::wait`, `std::barrier` and `std::latch`, anywhere in library code.
- MIT licence. No new dependency in 1e-1.
- `widgetbox::core` stays free of SDL, GPU and OS code. Only `src/sdl3/` touches SDL.
- Public headers are pure ASCII (CMake checks this): `-`, `>=`, `*`, never typographic symbols. Code points in comments are written `U+FFFD`.
- Warnings-clean: `-Wall -Wextra -Wpedantic -Werror` on every target, NDK Clang included.
- The UI is single-threaded. Every new handler runs inside a dispatch scope. A callback may remove any widget, its own included, and so may a Dropdown's list or a popup. That removal is deferred and must be safe (spec §6.4).
- Tests use doctest. Prefixes: core none, `text: `, `sdl3: `, `gpu: `. Test names never contain `;`. GPU tests (none are planned in 1e-1) would use `offscreen`, `LABELS gpu`, `RESOURCE_LOCK gpu` and `SKIP_RETURN_CODE 77`.
- **Android device testing** (Task 12 only) runs only through `cmake -DJOB=android -P tools/ci/run.cmake` or `tools/mobile/android_smoke.sh`. These use their own AVD on port 5580. Never query, install to or kill emulator-5554, emulator-5556 or any physical device, and never run a bare `adb`.
- All sizes in this plan are layout units unless they say px.
- In code, a braced list is never passed to a `std::span` parameter or to the 5-argument `nineSlice` overload. Spell the type (`wb::Rect{...}`) or use a named array.

## Review Focus

1. **A handler destroys its own widget while a popup is open.** For example, a Dropdown's `changed` handler removes the Dropdown, or a Checkbox's `toggled` removes its panel. Nothing may dangle, and the popup must go too. Test: Task 9, "removing a Dropdown from its changed handler while its list is open is safe".
2. **A finger lands on a button inside a ScrollArea and drags.** The list must scroll, the button must not click, and its pressed look must clear. Test: Task 8, "a touch drag beyond the slop pans and cancels the child's press".
3. **The window is resized, or the anchor moves, while a popup is open.** The popup is placed again and stays inside the window. Test: Task 4, "resizing the window re-places an open popup inside it".
4. **Pasting multi-line text, or text with invalid UTF-8, into a TextField.** The field stays single-line and valid UTF-8. Test: Task 11, "pasted newlines become spaces and invalid UTF-8 becomes U+FFFD".
5. **A Theme is mutated while a widget is mid-transition** (live preview, hot reload). The widget snaps to the new resolution, and no stale animation finishes later. Test: Task 1, "mutating the theme mid-transition snaps to the new style".

---

## Decisions

- **The relative state model is colour mixes, decided before the grammar** (notes 1e).
  - `StylePatch` gains `backgroundMix`, `foregroundMix` and `borderMix` (`ColorMix{Color toward; float amount}`). `applyTo` applies the absolute fields first, then each mix as `value = lerp(value, toward, amount)`. Since rules apply in ascending specificity, a state rule's mix tints whatever colour the lower-specificity type and tag rules produced.
  - So `Button:hover { background: mix(white, 6%) }` tints `Button.danger` too, and the four tagged state rules go away.
  - The 1e-2 grammar spells this `mix(<color>, <percent>)`. The three-argument `mix(a, b, pct)` is an absolute value.
  - With a skin there is nothing to tint: per-state skins are set absolutely.
  - **Visible change:** an untagged Button no longer turns primary-blue while pressed. Its press is a 12 % darken like every other button. Hovered and pressed together apply both mixes, hover first.
- **Focus ring in Style.** `Style::focusRing` is `FocusRing{color, width = 2, offset = 0}`. The ring's inner edge sits `offset` outside the bounds (CSS `outline-offset`). It is stroked `width` wide, with radius `style.radius + offset + width`. The default comes from `tokens.palette.focusRing`, which gives exactly today's ring rect. A transparent colour or a width <= 0 draws no ring.
- **Font family in Style** (the 1b deferral "font weights via the theme"). `Style::fontFamily` (empty means `tokens.fontFamily`) is what every text-drawing widget passes to the FontProvider. Weights are chosen by family name (`"Inter SemiBold"`). Real weight and style axes are deferred.
- **Style parts instead of sub-widgets.** A composite widget declares `styleParts()` (for example `{"indicator"}`), and each part has its own animated Style, resolved as `theme.resolve(type, tag, state, part)`.
  - A part's transition starts together with the widget's, but runs for the part's **own** `transitionSeconds`.
  - A rule matches a part only when `Selector::part` is equal, so part rules and widget rules never mix.
  - Parts use the widget's state.
  - This removes the dangling child-pointer class of bug (`Button::label_`) for good. Button, Checkbox, Radio, Dropdown and TextField draw their own text, and no widget keeps a raw pointer to a child the user can remove.
- **Theme re-resolution.** `Theme::generation()` is a process-unique `std::uint64_t` (a global `std::atomic<std::uint64_t>` counter, `fetch_add` only). It is renewed by construction, copying, `rule()`, `setTokens()`, `clearRules()` and `assign()`. Each widget records the `const Theme*` and generation it resolved against. The style pass snaps a widget (its parts too) without animating, and invalidates layout, when either one differs. `assign(const Theme&)` replaces tokens and rules but keeps the object's identity, which is how 1e-2's hot reload swaps a theme under every widget that uses it.
- **Hit-testing and overlays** (notes 1e, decided together).
  - Row, Column, Grid and Canvas construct with `setHitTestVisible(false)`, so a full-window layout container no longer swallows clicks. Panel stays hit-testable (a card blocks what is under it). Plain `Widget` keeps the default `true`.
  - Each Window has an **overlay layer** (`Window::overlay()`). It is arranged in `contentRect()` after the root, painted after the root with the window viewport as its only clip, hit-tested before the root, and visited after the root by focus navigation. The overlay itself is not hit-test visible.
  - **Popups never leave their OS window.** A popup opens only in its anchor's window, and is flipped and clamped inside it. On a detached window it lives in that window's overlay. Native popup windows (menus that extend past the window edge) are Layer 2.
  - ScrollArea and Panel clips do not apply to the overlay. A popup whose anchor's `visibleBounds()` becomes empty (scrolled away, hidden, removed) closes.
- **Popup dismissal.** A dismissible popup (the default) closes on a pointer Down outside it. That Down is consumed and not delivered, as with native menus, so clicking the Dropdown again only closes it. Escape, gamepad B or Back (key-down) close the topmost dismissible popup and are consumed. Focus that was inside a closing popup returns to its anchor.
- **Gamepad focus navigation** (spec §7 Layer 1 input) is already met: D-pad spatial navigation and A to activate (1a). 1e adds B to close popups, and Slider consumes D-pad left/right while focused. Analog-stick navigation and focus maps are Layer 3.
- **Hover refresh** (must fix).
  - The mouse/pen hover owner's last position (layout units) is kept in `hoverPos_`. A Leave from that pointer clears it.
  - A `hoverDirty_` flag is set by `invalidateLayout`, `setVisible`, `setEnabled`, `setHitTestVisible` (moved out of line into `widget.cpp`) and removal.
  - After layout, `update()` re-hit-tests at `hoverPos_`. It skips this when there is no position, when the owner is touch, or while the owner has **any** capture entry, live or dropped. A dropped entry already means "ignored until the next Down", and this extends that rule.
  - Inside tests (hover while captured, and a click's release) use `Widget::visibleBounds()`, which is the bounds intersected with every clipping ancestor.
- **Overlay ownership and lifetime** (the coordinator's rulings on pre-flight findings 8-13). Every rule below works within the existing DispatchGuard and deferred-removal rules.
  - **Styles.** `Context::updateStyles` and `setTheme`'s `snapStyleTree` visit the overlay after the root, and so does hover refresh. Layout invalidation needs nothing extra: it is per window (`layoutDirty_`).
  - **Theme.** `protected: virtual const Widget* themeSource() const { return nullptr; }`. `Widget::theme()` walks parents, but at a widget whose `themeSource()` is non-null it continues from that widget instead of its parent. `Popup` returns its anchor, so a popup, and everything in it, looks like its anchor (scoped themes included). Opening against a different anchor changes the resolved `const Theme*`, and the 1e-1 generation check snaps the popup on the next update.
  - **Teardown.** `Window::teardown` runs in three steps:
    1. Tear down the overlay's **children**, so every popup goes first.
    2. Tear down the root. Its `destroyed` handlers can still reach `overlay()`, which stays alive like `rootPtr_`.
    3. Tear down the overlay widget itself, together with anything step 2 added to it.

    `Popup::open` is a no-op (the popup stays closed) when the anchor or any of its ancestors is dying, or the window is tearing down.
  - **Popup stack and tooltip pointer.** These are raw pointers, and `Window::onSubtreeUnavailable` purges them: it erases every stack entry inside the subtree and clears the tooltip pointer if it is inside the subtree. That hook already runs for hide, disable, `remove()` and `~Widget` (`Context::forget`), so a popup removed directly, without `close()`, never dangles.
  - **`close()`** records whether focus was inside the popup *before* hiding it (hiding clears focus). It then hides the popup (which purges the stack), emits `closed`, and focuses the anchor if focus was inside.
  - **Connections.** Every cross-widget connection is a `ScopedConnection` member of the widget whose lambda captures `this`, so whichever side dies first disconnects:
    - Popup holds `anchorGone_` on `anchor->destroyed` (close and forget the anchor).
    - Dropdown holds `popupGone_` on `popup->destroyed` (null `popup_`).
    - Dropdown's cleanup is in `~Dropdown`, not on its public `destroyed`: if `popup_` is set, it calls `popup_->remove()`. Teardown holds a DispatchGuard, so that removal is deferred, which is safe.
  - **Timers.** Window teardown cancels the tooltip timer, and so does every tooltip hide. TextField cancels its caret timer on blur and in `~TextField` (`context()` is still valid there).
  - **Auto-close never runs user code mid-arrange.** The overlay's arrange only *marks* popups to close (anchor gone or `visibleBounds()` empty). `layoutWindows` closes them after its arrange loop, still inside its DispatchGuard. A handler that invalidates layout is laid out on the next update, as today.
- **ScrollArea.**
  - It clips its children (`clipsChildren`) and lays them out as a Column, offset by `-scrollOffset`.
  - The wheel moves 48 units per notch, and an event is handled only if the offset changed, so a wheel at the limit chains to an outer ScrollArea.
  - Touch: a bubbling touch Move more than 8 units from its Down, along a scrollable axis, takes the capture (`capturePointer`). The old capturer gets Cancel and no click. After that the pan is 1:1.
  - The mouse never drag-scrolls content. It drags the overlay scrollbar thumb (thickness 6, inset 2, minimum length 24) or pages by clicking the track.
  - PageUp/PageDown move by the viewport height minus 16, and Home/End jump to the ends. They apply when the key bubbles to the ScrollArea unhandled.
  - Keyboard or gamepad focus moves call `scrollIntoView()`.
  - Momentum, overscroll and fading scrollbars are Layer 4.
- **TextField editing model.**
  - `text_` is UTF-8. Caret and anchor are byte offsets, always on a **caret stop** from `FontProvider::caretStops`. Stops are cluster starts from HarfBuzz, plus code points that are not marks inside multi-code-point clusters, split evenly. Full UAX #29 graphemes are deferred with UAX #14.
  - Movement is logical (byte order). Visual movement in bidi text is deferred with UAX #9.
  - The shortcut modifier is ctrl **or** super (Cmd).
  - Keys: Left/Right (Shift extends, the shortcut modifier moves by word), Home/End, Backspace/Delete (shortcut deletes a word), Shortcut+A/C/X/V/Z, and Shortcut+Shift+Z to redo. Enter emits `submitted`. Escape, Tab and Up/Down are never consumed.
  - Clipboard goes through `PlatformBackend` (`Context::platform()`). Pasted and `setText` text has CR/LF turned into spaces and invalid UTF-8 replaced with U+FFFD.
  - Undo keeps 64 snapshots. A run of consecutive insertions coalesces into one entry.
  - Pointer: a click puts the caret at the nearest stop, and a double-click (within 0.4 s and 4 units) selects a word. A mouse or pen drag selects.
  - **Touch** (pre-flight finding 19). If the field was already focused before this Down, a touch drag moves the caret, and the Moves are consumed. Otherwise (this Down gave it focus) touch Moves are not consumed, so an enclosing ScrollArea pans. The field tells the two apart with a flag that its own `focused` handler sets during the Down.
    - Touch never selects: long-press selection and selection handles are Layer 4.
    - A pan that starts on an unfocused field has already focused it and shown the keyboard on Down. That is recorded for Layer 4 (keyboard avoidance).
  - Tab or gamepad focus selects all; a click does not.
  - The caret is 1 unit wide (at least 1 px) and blinks every 0.53 s on Context timers while focused. Selection is `palette.primary` at alpha 0x66. The minimum **content** width is 160, so the measured width is 160 plus the horizontal padding. Horizontal scroll keeps the caret inside the content box.
  - Password mode and an editable ComboBox are deferred (Layer 2 forms).
- **IME composition.** SDL's `SDL_EVENT_TEXT_EDITING` becomes `TextEditingEvent{utf8, cursor, length}`, where cursor and length are in code points, as SDL reports them, and -1 means unset. TextField draws the preedit inline at the caret with a 1-unit underline, and never puts it in `text()`. `wb::App` sets `SDL_HINT_IME_IMPLEMENTED_UI=composition` before `SDL_Init`, so the OS draws only the candidate list. Embedded hosts are told to set it themselves. Without it, composition is drawn by the OS and commits still arrive as `TextInputEvent`.
- **Caret rectangle** (1d left it to 1e).
  - `Widget::textInputArea()` returns the focused field's content box and caret x, in layout units.
  - After layout, `update()` sends `PlatformBackend::setTextInputArea(id, rect * userScale, cursorOffset * userScale)`. It sends when the rect or cursor moved by more than 0.5 logical units, or when text input has just started.
  - sdl3 converts the values to SDL window coordinates and calls `SDL_SetTextInputArea`.
- **Dropdown.**
  - It is a select-only dropdown. An editable ComboBox needs TextField plus a filtered list and is deferred to Layer 2.
  - Its list is a Popup in the overlay, matching the anchor's width, at most 320 high, holding a ScrollArea of `DropdownItem`s.
  - An editable ComboBox is **accepted as Layer 2** (pre-flight finding 18). The spec's "Dropdown/ComboBox" is met by the select-only Dropdown.
  - It opens on activate (click, Enter, Space, gamepad A). Up/Down (and the D-pad) move between items and are consumed. Enter, Space or A choose. `changed(int)` fires only when the index changes.
- **Tooltip.**
  - `Widget::setTooltip(std::string)`. A mouse or pen hover resting 0.5 s on a widget shows the nearest ancestor-or-self tooltip text. The tooltip sits below the widget, centred, wraps at 320 units, and is a non-dismissible popup that is never hit-test visible.
  - It hides on a hover change, any pointer Down, any key-down or a scroll.
  - Touch never shows tooltips (long-press is Layer 4).
- **Per-axis preferred size.** `LayoutParams::preferred` becomes `PreferredSize{std::optional<float> w, h}`. It is implicitly constructible from `Size`, so `= Size{..}` still compiles.
  - With both axes set, the widget is not measured.
  - With one axis set, the widget is measured with that axis's available size fixed to it, and then that axis is overridden. So `preferred.w = 420` gives wrapped text its height for width 420.
- **Culling uses ink bounds.** `virtual Rect Widget::inkBounds() const`: the bounds, united with the shadow's quad (offset, expanded by 1.5 * blur), and the focus ring (offset + width) while it shows.
- **nineSlice sub-regions.** `NineSlice::region` (texture px, empty means the whole texture). `Painter::nineSlice` gains a region overload, and the old signature forwards with the full texture.
- **Text-layer follow-ups (1b reviews).**
  - Tab stops: a tab advances to the next multiple of 4 space advances after the pen x, measured from the line start. This holds in FontSystem and MonoTestFont.
  - `FontProvider::atlasGeneration()` counts evictions. Any widget that caches a GlyphRun must re-shape when it changes. No 1e widget caches runs: TextField caches stops only, which do not depend on the atlas.
  - Adaptive `maxPages`: if the previous frame alone used more pages than the limit, the limit rises to that count (at most `4 * maxPages`) instead of evicting.
- **Out of scope, recorded:** UAX #9/#14/#29, password fields, editable ComboBox, indeterminate ProgressBar, vertical Slider, double-click timing from the platform, native popup windows, multi-line editing (all Layer 2); analog-stick navigation (Layer 3); momentum, fading scrollbars, long-press tooltips (Layer 4).

---

## File Structure

```
include/widgetbox/theme.hpp        ColorMix, FocusRing, Style/StylePatch fields, Selector::part,
                                   Theme::generation/setTokens/clearRules/assign, NineSlice::region
include/widgetbox/widget.hpp       PreferredSize, operator|(WidgetState, I), Role values, styleParts/partStyle,
                                   inkBounds, visibleBounds, capturePointer, setCheckedState, tooltip,
                                   scrollIntoView/reveal, cursor, textInputArea
include/widgetbox/widgets.hpp      Button (own text), Spacer, Separator, Image, Checkbox, Radio, Slider,
                                   ProgressBar, Dropdown
include/widgetbox/popup.hpp        (new) Placement, Popup
include/widgetbox/scroll_area.hpp  (new) ScrollArea
include/widgetbox/text_field.hpp   (new) TextField
include/widgetbox/widgetbox.hpp    includes the new headers
include/widgetbox/event.hpp        Key::PageUp/PageDown, TextEditingEvent
include/widgetbox/font.hpp         CaretStop, caretStops, atlasGeneration
include/widgetbox/painter.hpp      nineSlice region overload, strokePolyline
include/widgetbox/context.hpp      Window::overlay, hover refresh state, popup stack, tooltip state,
                                   text-input-area state; Context::platform()
include/widgetbox/backend.hpp      PlatformBackend::setTextInputArea (default no-op)
include/widgetbox/layout.hpp       containers not hit-testable
include/widgetbox/text.hpp         FontSystem caretStops/atlasGeneration/effectiveMaxPages
include/widgetbox/sdl3.hpp         Platform::setTextInputArea, IME hint docs
src/core/theme.cpp, themes_builtin.cpp, widget.cpp, render.cpp, layout.cpp, painter.cpp,
  input.cpp, focus.cpp, context.cpp, mono_test_font.cpp, widgets.cpp
src/core/widget_text.hpp/.cpp      (new) shared measure/paint of a widget's own text
src/core/popup.cpp, toggles.cpp, range_widgets.cpp, scroll_area.cpp, dropdown.cpp,
  text_field.cpp                   (new)
src/text/font_system.cpp, layout.cpp/.hpp, glyph_atlas.cpp, glyph_cache.cpp
src/sdl3/events.cpp, platform.cpp, app.cpp
CMakeLists.txt                     WIDGETBOX_CORE_SOURCES
tests/core/test_theme.cpp, test_layout.cpp, test_painter.cpp, test_paint.cpp, test_input.cpp,
  test_text_layout_core.cpp, test_popup.cpp, test_widgets.cpp, test_toggles.cpp, test_range.cpp,
  test_scroll_area.cpp, test_dropdown.cpp, test_tooltip.cpp, test_text_field.cpp, test_ime.cpp
  (new files as named)
tests/text/test_caret.cpp (new), test_atlas.cpp
tests/sdl3/test_events.cpp, test_platform.cpp
tests/mobile/smoke_app.cpp
README.md, docs/guides/mobile.md, docs/superpowers/notes/2026-10-21-layer1a-followups.md
```

The core test glob (`tests/core/*.cpp`) picks up new files. New core sources are added to `WIDGETBOX_CORE_SOURCES`.

---

### Task 1: Theme model: relative mixes, focus ring, font family, parts, generations

**Files:**
- Modify: `include/widgetbox/theme.hpp`, `include/widgetbox/widget.hpp`, `src/core/theme.cpp`, `src/core/themes_builtin.cpp`, `src/core/widget.cpp`, `src/core/render.cpp`, `src/core/widgets.cpp` (Label uses `style().fontFamily`)
- Test: `tests/core/test_theme.cpp`, `tests/core/test_paint.cpp`

**Interfaces:**
- Produces (theme.hpp):
  - `struct ColorMix { Color toward; float amount = 0; friend bool operator==(const ColorMix&, const ColorMix&) = default; };` `amount` is cleaned to [0, 1], and NaN becomes 0.
  - `struct FocusRing { Color color{0, 0, 0, 0}; float width = 2, offset = 0; friend bool operator==(const FocusRing&, const FocusRing&) = default; };`
  - `Style` gains `FocusRing focusRing;` and `std::string fontFamily;`.
  - `StylePatch` gains `std::optional<ColorMix> backgroundMix{}, foregroundMix{}, borderMix{};`, `std::optional<FocusRing> focusRing{};` and `std::optional<std::string> fontFamily{};`. In `applyTo`, the mixes run after every absolute field.
  - `lerp(Style)`: focusRing colour, width and offset interpolate. `fontFamily` snaps at t >= 0.5.
  - `Selector::part` (`std::string`, empty means the widget itself). `matches(type, tag, state, std::string_view part = {})` requires `part == this->part`. Specificity is unchanged.
  - `Theme::resolve(std::string_view type, std::string_view tag, std::uint8_t state, std::string_view part = {}) const`. Defaults before rules: foreground `palette.text`, border `palette.border`, fontSize and fontFamily from tokens, focusRing `{palette.focusRing, 2, 0}`.
  - `std::uint64_t Theme::generation() const`, `void setTokens(ThemeTokens)`, `void clearRules()`, `void assign(const Theme& other)`. The copy constructor and copy assignment copy the content and take a fresh generation.
- Produces (widget.hpp):
  - `enum class Role { Generic, Panel, Label, Button, Window, Image, Checkbox, Radio, Slider, ProgressBar, TextField, Dropdown, ScrollArea, Separator, Popup, Tooltip };`. The whole extension lands here, so every later task can use it.
  - `template<std::integral I> constexpr std::uint8_t operator|(WidgetState, I)`.
  - `protected: virtual std::span<const std::string_view> styleParts() const { return {}; }`.
  - `protected: const Style& partStyle(std::size_t i) const`. It is resolved lazily, animated with the widget's transitions and snapped with it. An out-of-range `i` asserts and returns the widget style.
  - `StyleState` records `const Theme* theme` and `std::uint64_t generation`.
- Built-in rules (`themes_builtin.cpp`, with `hoverMix = isLight ? ColorMix{black, 0.04f} : ColorMix{white, 0.06f}` and `pressMix = {black, 0.12f}`):
  - `Button:hover {backgroundMix: hoverMix}` and `Button:pressed {backgroundMix: pressMix}` replace the untagged hover/pressed rules and all four tagged state rules.
  - `Button.primary` and `Button.danger` keep `{background c, foreground onPrimary, border c}`.
  - The other rules are unchanged.

- [ ] **Step 1: Write the failing tests** in `test_theme.cpp` (and the ring test in `test_paint.cpp`):
  - "relative mixes tint the colour that lower-specificity rules produced":
    - `t.rule({"Button"}, {.background = red})`, `t.rule({"Button", "x"}, {.background = blue})`, `t.rule({"Button", "", wb::Hovered}, {.backgroundMix = wb::ColorMix{white, 0.5f}})`.
    - `CHECK(t.resolve("Button", "x", wb::Hovered).background == lerp(blue, white, 0.5f))`.
    - The untagged result is `lerp(red, white, 0.5f)`.
  - "built-in hover and press tint every button tag": for dark and light, and for tags `""`, `"primary"`, `"danger"`, with `base = resolve(tag, 0).background`:
    - `Hovered` gives `lerp(base, hoverToward, hoverAmount)`.
    - `Pressed` gives `lerp(base, black, 0.12f)`.
    - `Hovered | Pressed` gives `lerp(lerp(base, hoverToward, hoverAmount), black, 0.12f)`.
    - The tagged foreground stays `onPrimary` in every state.
  - "built-in button rules" (edited): `resolve("Button", "", wb::Pressed).background == lerp(p.surfaceRaised, black, 0.12f)` and foreground `p.text`. The other assertions stay.
  - "the focus ring comes from the style":
    - Default: the ring's outermost vertex is 2 units outside the bounds on each side, as before.
    - With `{"Button"} {.focusRing = wb::FocusRing{red, 3, 1}}` and focus visible: max vertex x == `(bounds.x + bounds.w + 4) * scale`.
    - `{.focusRing = wb::FocusRing{}}` (transparent) emits no ring.
  - "fontFamily in the style reaches the font provider": `struct Recorder : wb::MonoTestFont`, overriding only `measure` and `shape` so that Task 10's new pure virtual does not break it, sees `"Inter SemiBold"` after `{"Label"} {.fontFamily = "Inter SemiBold"}`, and the token family otherwise.
  - "part rules match only parts":
    - `t.rule({"Checkbox", "", 0, "indicator"}, {.radius = 3})`.
    - `resolve("Checkbox", "", 0, "indicator").radius == 3`, and `resolve("Checkbox", "", 0).radius == 0`.
    - `t.rule({"Checkbox"}, {.radius = 9})` leaves the part at 3.
  - "partStyle animates with the widget state on its own duration":
    - A probe widget with parts `{"knob"}`, rules `knob {background a, transition 0.2}`, `knob:hover {background b}`, and widget transition 0.
    - Set Hovered, then `update(0.1)`: the widget style is already final, and the part background is strictly between a and b.
    - After `update(0.2)` the part background equals b.
  - "a theme mutated after setTheme re-resolves on the next update without animating": `auto t = wb::themes::fromTokens(wb::themes::darkTokens()); ctx.setTheme(t);` then `t->rule({"Button"}, {.radius = 9}); ctx.update(0);` gives `b.style().radius == 9`.
  - "mutating the theme mid-transition snaps to the new style": hover a Button, `update(0.05)` (mid-transition), `t->rule({"Button", "", wb::Hovered}, {.background = green})`, `update(0)`. The background is `green` exactly. A further `update(0.2)` leaves it green.
  - "assign keeps identity and renews the generation"; "copies get a fresh generation"; "generations differ across distinct themes".
  - "WidgetState on either side of | yields a mask": `static_assert(std::is_same_v<decltype(wb::Hovered | 1), std::uint8_t>)` and `(wb::Hovered | 2) == 3`.
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` fails: no `wb::ColorMix`.
- [ ] **Step 3: Implement** as specified. `Widget::paint` draws the ring from `style().focusRing`.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build --output-on-failure` (the whole suite: every existing theme and paint test still passes), then `ctest --test-dir build-clang`.
- [ ] **Step 5: Commit.** `feat(core): relative colour mixes, focus ring and font family in Style, style parts, theme generations`

---

### Task 2: Per-axis preferred size, ink-bounds culling, nine-slice regions, polylines

**Files:**
- Modify: `include/widgetbox/widget.hpp`, `include/widgetbox/theme.hpp` (`NineSlice::region`), `include/widgetbox/painter.hpp`, `src/core/layout.cpp`, `src/core/painter.cpp`, `src/core/render.cpp`, `src/core/widget.cpp`
- Test: `tests/core/test_layout.cpp`, `tests/core/test_painter.cpp`, `tests/core/test_paint.cpp`

**Interfaces:**
- Produces:
  - `struct PreferredSize { std::optional<float> w, h; PreferredSize() = default; PreferredSize(Size s) : w(s.w), h(s.h) {} };`, and `LayoutParams::preferred` is a `PreferredSize`.
  - In `preferredOf`, both axes set means no measure. One axis set means measure with that axis's available size equal to the cleaned value, then override that axis.
  - The Row re-measure pass (`layout.cpp:142`) skips only a child whose `preferred.h` is set.
  - `virtual Rect Widget::inkBounds() const`. `paintTree` culls on `inkBounds().intersect(clip).empty()`.
  - `NineSlice::region` (`Rect`, texture px, empty means `{0, 0, textureSize}`).
  - `void Painter::nineSlice(TextureId, Rect dst, Insets slicePx, Size textureSize, Rect regionPx, Color tint = white)`. The uvs are `(region.x + ...) / textureSize`. The old overload forwards `{0, 0, textureSize.w, textureSize.h}`.
  - `void Painter::strokePolyline(std::span<const Vec2> pts, float width, Color c)`: an anti-aliased open polyline with mitred joins (bevelled when the miter is longer than 2 * width), in layout units. Fewer than 2 points, or width <= 0, emits nothing.

- [ ] **Step 1: Write the failing tests:**
  - test_layout:
    - "preferred width alone measures height for that width": a wrapping Label with 30 characters (MonoTestFont 14: 8.4 per character, line 16.8), `preferred.w = 100` and `crossAlign = wb::Align::Start`, in a 300-wide Column. Its bounds have `w == 100`, and `h == label.measure({100, inf}).h`. Preferred is a preference, not a cap: under the default `Align::Fill` the width is the column's.
    - "preferred height alone keeps the measured width".
    - "preferred from a Size still sets both axes" (the existing `= wb::Size{..}` call sites compile unchanged).
  - test_paint:
    - "a shadow reaching into the clip is painted though the bounds are outside": a Panel placed at y = window height + 2, shadow offset `{0, -8}` and blur 4, gives exactly one `Effect::Shadow` command.
    - "a focus ring reaching into the clip is painted".
    - "ink outside the clip is still culled".
  - test_painter: new tests
    - "nineSlice samples a texture sub-region": region `wb::Rect{32, 0, 32, 32}`, textureSize `{64, 64}`, slice 8. Every u is in `[0.5, 1]` and every v in `[0, 0.5]`; the first inner u is `40.f / 64`.
    - "strokePolyline stays within half the width plus one px of the path": a named `wb::Vec2` array. Every vertex is within that distance of the nearest segment, and fewer than 2 points emit nothing.
  - test_painter: coverage tests, written as **edits** of existing tests (they pass before Step 3, which is accepted)
    - `:184` "nineSlice grid lines land on whole pixels": add the scales 1.25 and 1.5, and check that each cell's right x equals the next cell's left x bit for bit.
    - `:116` "nineSlice shrinks borders when dst is smaller than the slices": add dst 10x10 with slice 8, which gives 5-unit corners, and check that each border's px width differs from the exact value by less than 1 (the documented ±1 px shift).
    - `:121` "glyphs emit one quad per rect with the given effect": add `CHECK(dl.commands[0].effect == wb::Effect::SdfText)`.
    - Add "glyphRun with pages A, B, A makes three commands" and "glyphRun with a short pages array uses the atlas for the rest" to the glyphRun tests.
- [ ] **Step 2: Run them to verify they fail.** Compile error: `preferred.w` has no member. The edited coverage tests are expected to pass once it compiles.
- [ ] **Step 3: Implement** as specified. `Widget::paint` passes `skin->region`.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build --output-on-failure`.
- [ ] **Step 5: Commit.** `feat(core): per-axis preferred size, ink-bounds culling, nine-slice regions, strokePolyline`

---

### Task 3: Clip-aware inside tests, hover refresh, pass-through containers, capture transfer

**Files:**
- Modify: `include/widgetbox/widget.hpp`, `include/widgetbox/context.hpp`, `include/widgetbox/layout.hpp`, `include/widgetbox/event.hpp`, `src/core/input.cpp`, `src/core/widget.cpp`, `src/core/context.cpp`, `src/core/layout.cpp`, `src/sdl3/events.cpp`
- Test: `tests/core/test_input.cpp`, `tests/sdl3/test_events.cpp`

**Interfaces:**
- Produces:
  - `Rect Widget::visibleBounds() const`: the bounds intersected with every ancestor whose `clipsChildren()` is true. It is empty when nothing shows.
  - `protected: bool Widget::capturePointer(const PointerEvent& e)`. If `e`'s pointer is captured by this widget or a descendant, the capture moves to this widget, keeping its buttons, with `primary = false` (so no click). The old capturer receives `PointerAction::Cancel` through its own `handleEvent` only (no bubbling), and Pressed is refreshed on both. It returns false otherwise.
  - `Window` private: `std::optional<Vec2> hoverPos_` (the mouse/pen owner's last position; cleared by that pointer's Leave) and `bool hoverDirty_`. `void refreshHover()` runs in `Context::update` after `layoutWindows()`, with the skip rules from Decisions. `Widget::setHitTestVisible` moves out of line into `widget.cpp`, so it can set `hoverDirty_`.
  - `Key::PageUp`, `Key::PageDown` (appended before `Back`). SDL maps `SDLK_PAGEUP` and `SDLK_PAGEDOWN`.
  - `Row`, `Column`, `Grid`, `Canvas` constructors call `setHitTestVisible(false)`. `Panel`'s constructor calls `setHitTestVisible(true)`.

- [ ] **Step 1: Write the failing tests** (test_input, with the existing `place`, `pointer`, `click` and `has` helpers):
  - "a release over the clipped-away part of a button is not a click": a Panel (clips) at 0..100 holds a Button at 50..150. Down at 75 and Up at 125 give `clicks == 0`. Up at 90 gives 1.
  - "hover under a capture ignores the clipped part".
  - "hiding the hovered widget hovers what is underneath on the next update": a mouse Move hovers `top` over `bottom`; after `top.setVisible(false); ctx.update(0);`, `has(bottom, wb::Hovered)`.
  - "re-enabling restores hover without a pointer move".
  - "a layout move updates hover": change the offsets so the widget moves away from the pointer, then `update(0)`: no widget is hovered.
  - "refresh never gives hover to a touch" and "refresh leaves hover alone while the owner holds a capture, live or dropped". The existing assertion in "hiding an ancestor of the captured widget ..." (`test_input.cpp:297`) stays unchanged and passes.
  - "after a Leave, a layout change hovers nothing".
  - "layout containers pass clicks through": a Button is under a full-window Column added after it; a click there makes the Button emit `clicked`. A full-window Panel still blocks it.
  - "capturePointer moves a touch capture to an ancestor":
    - A child Probe sits inside a parent Probe that calls `capturePointer` on the first Move.
    - Touch Down on the child, Move, Up: the child's `got` ends with `Cancel`, and it has no activation.
    - The parent receives the Up, and has no activation.
  - sdl3 test_events: "page keys map to PageUp and PageDown".
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `Key::PageUp`.
- [ ] **Step 3: Implement** as specified. Edit existing tests that relied on a container being hit (a grep for `hitTest` and `Column` in test_input shows the candidates) by placing a hit-testable Probe instead. Do not change the assertions.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build --output-on-failure`, then `ctest --test-dir build-asan -R "hover|capture|click"`.
- [ ] **Step 5: Commit.** `fix(core): clip-aware inside tests, hover refresh after layout, pass-through containers, capture transfer`

---

### Task 4: Overlay layer and Popup

**Files:**
- Create: `include/widgetbox/popup.hpp`, `src/core/popup.cpp`
- Modify: `include/widgetbox/context.hpp`, `include/widgetbox/widget.hpp` (`themeSource`), `src/core/widget.cpp` (`theme()`), `src/core/context.cpp` (create the overlay before the root; tear it down in the three steps from Decisions; lay it out after the root; include it in `updateStyles` and the `setTheme` snap), `src/core/input.cpp`, `src/core/focus.cpp`, `src/core/render.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`
- Test: `tests/core/test_popup.cpp`

**Interfaces:**
- Produces:
  - `Widget& Window::overlay()`. Its typeName is `"Overlay"`, it is not hit-test visible, and it is arranged in `contentRect()`. Non-popup children use Canvas anchors. Every open Popup is placed by its anchor.
  - `enum class Placement { Below, Above, Right, Left };`
  - `class Popup : public Panel`:
    - `Popup& open(Widget& anchor, Placement p = Placement::Below)`. It throws `std::logic_error("wb::Popup: the anchor must be in the popup's window")` when `anchor.window() != window()`. It is a no-op when the anchor or an ancestor is dying, or the window is tearing down. Otherwise it shows the popup, raises it to the top of the overlay, pushes it on the window's popup stack, and connects `anchorGone_` (a `ScopedConnection` member).
    - `void close()`: the order in Decisions (record focus-inside, hide, emit `closed`, refocus the anchor).
    - `const Widget* themeSource() const override` returns the anchor.
    - `bool isOpen() const`, `Widget* anchor() const`.
    - `Popup& setDismissible(bool)` (default true), `Popup& setGap(float)` (default 4), `Popup& setAlign(Align)` (Start/Center/End along the anchor edge, default Start), `Popup& setMatchAnchorWidth(bool)` (default false).
    - `Signal<> closed;`. typeName `"Popup"`, `Role::Popup`. It starts hidden.
  - **Placement.** Below: `y = anchor.y + anchor.h + gap`. If the measured height does not fit below, and there is more room above, it flips to Above. The height is clamped to the larger room, and x is clamped into the overlay rect. Right and Left are the same with the axes swapped. The anchor rect is read after the root is laid out, every layout pass.
  - **Auto-close:** the anchor is destroyed (`anchorGone_`), or its `visibleBounds()` is empty at layout. In the layout case the arrange only marks the popup, and `layoutWindows` closes it after the arrange loop.
  - **Purge:** `Window::onSubtreeUnavailable` erases popup-stack entries inside the subtree.
  - **Input:** a pointer Down outside the topmost dismissible open popup closes it and is not dispatched. A key-down of Escape or Back, or a gamepad-down of B, closes the topmost dismissible popup and is consumed, before the focused widget sees it.
  - **Focus:** `collectFocusable` visits the root, then the overlay.

- [ ] **Step 1: Write the failing tests** (`test_popup.cpp`):
  - "an open popup is painted after the root and hit-tested first".
  - "a popup is placed below its anchor and flips above when there is no room": window 200x200, anchor at y 150..170, content 60 high with padding 0: `popup.bounds().y == 150 - 4 - 60`.
  - "a popup is clamped into the window": anchor at x 180, popup 60 wide: `bounds().x == 140`.
  - "resizing the window re-places an open popup inside it": `w.resize({120, 200}); ctx.update(0);` gives `bounds().x + bounds().w <= 120`.
  - "a click outside a dismissible popup closes it and is not delivered": the Button underneath has `clicks == 0` and `!popup.isOpen()`. With `setDismissible(false)`, the click is delivered and the popup stays open.
  - "Escape, gamepad B and Back close the topmost popup and return focus to the anchor": two stacked popups, and each key closes one.
  - "destroying or hiding the anchor closes the popup".
  - "an anchor clipped out of view closes the popup" (move the anchor outside a clipping Panel).
  - "open() with an anchor in another window throws".
  - "Tab visits the root, then open popups".
  - "an empty overlay does not swallow clicks".
  - "a popup uses its anchor's scoped theme, animates and snaps on theme change": the anchor sits in a Panel scoped to `themes::light()`, so the popup's `style().background` is light's `surfaceRaised`. `ctx.setTheme(...)` and a mutation of the scoped theme both re-resolve it. A Button inside the popup, hovered, is mid-transition after `update(0.05)` (so `updateStyles` reaches the overlay).
  - "removing an open popup, then pressing Escape, is safe" (ASan).
  - "a root destroyed handler may use the overlay during window teardown": the handler calls `w.overlay().children().size()` and `popup.open(anchor)` (a no-op), and `ctx.destroyWindow(w)` is clean under ASan.
  - "an anchor removed from the closed handler during auto-close is safe": the auto-close runs after the arrange loop (ASan).
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `widgetbox/popup.hpp`.
- [ ] **Step 3: Implement** as specified, with the ownership rules from Decisions ("Overlay ownership and lifetime"). Window, a friend of Widget, reorders overlay children to raise a popup.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "popup|overlay" --output-on-failure`, then the whole suite and `build-asan`.
- [ ] **Step 5: Commit.** `feat(core): per-window overlay layer and Popup with placement, flip, clamp and light dismiss`

---

### Task 5: Button draws its own text; Spacer, Separator, Image, Frame

**Files:**
- Create: `src/core/widget_text.hpp`, `src/core/widget_text.cpp`
- Modify: `include/widgetbox/widgets.hpp`, `src/core/widgets.cpp`, `src/core/themes_builtin.cpp`, `CMakeLists.txt`
- Test: `tests/core/test_widgets.cpp` (new), `tests/core/test_paint.cpp`, `tests/core/test_input.cpp` (Button-label tests)

**Interfaces:**
- Consumes: `Role` values (Task 1).
- Produces:
  - `detail` (private header):
    - `Size measureText(const Widget& w, std::string_view text, const TextOptions& o)`, using `style().fontFamily` (or the token family), `fontSize` and the window scale.
    - `void paintText(Painter& p, const Widget& w, std::string_view text, Rect box, Color c, const TextOptions& o, Align h = Align::Start)`: vertically centred, clipped to `box` only when it overflows.
    - Label is rewritten on top of these, with no behaviour change.
  - **Button:**
    - It keeps `std::string text_` and has no internal child. `text()` returns `const std::string&`.
    - Children the user adds (icons) are laid out left to right before the text: spacing 6, vertically centred, each at its preferred size. `arrange` calls `setHitTestVisible(false)` on each child it lays out, so a click on an icon lands on the Button.
    - `measure` = children widths + 6 between items + text width + padding; height = max(children, text) + padding.
    - The text is drawn in `style().foreground`.
  - `class Spacer : public Widget { explicit Spacer(float size = 0); }`: size 0 sets `layout().stretch = 1` and measures `{0, 0}`; otherwise it measures `{size, size}`. It is not hit-test visible. typeName `"Spacer"`.
  - `enum class Orientation { Horizontal, Vertical };`
  - `class Separator : public Widget { explicit Separator(Orientation o = Orientation::Horizontal); }`:
    - Horizontal measures `{0, t}` and vertical `{t, 0}`, where `t = style().borderWidth`.
    - It fills its bounds with `style().border` and is not hit-test visible. typeName `"Separator"`.
  - `enum class ImageFit { Contain, Cover, Fill, None };`
  - `class Image : public Widget`:
    - `Image(TextureId tex, Size natural, Rect uv = {0, 0, 1, 1})`, `setTexture(TextureId, Size, Rect uv = {0, 0, 1, 1})`, `setFit(ImageFit)` (default Contain), `setTint(Color)`.
    - It measures `natural` + padding.
    - Contain letterboxes centred. Cover and None crop the **uv** (never a clip) and centre. Fill stretches.
    - typeName `"Image"`.
  - Built-in rules:
    - `Panel.frame {background transparent, border palette.border, borderWidth tokens.borderWidth}`.
    - `Separator {border palette.border, borderWidth 1}`.

- [ ] **Step 1: Write the failing tests** (test_widgets):
  - "a Button has no children until the user adds some, and removing them is safe": `CHECK(b.children().empty())`. Add a 16x16 Probe, remove it, update and paint: the text glyph count is unchanged.
  - "Button lays out added children before its text": padding 12, so the icon's `bounds().x == b.bounds().x + 12`, and the first glyph x is >= `icon right + 6`.
  - "clicking a Button's icon clicks the Button": the icon Probe records no Down, and `clicked` fires once.
  - "Spacer with no size stretches in a Row" and "Spacer(8) measures 8 by 8".
  - "Separator paints a border-coloured line one unit thick across its width".
  - "Image Contain letterboxes and centres": natural 100x50 in a 100x100 box gives dst `{0, 25, 100, 50}`.
  - "Image Cover crops the uv": the same box gives uv `{0.25, 0, 0.5, 1}` and dst the full box.
  - "Image None keeps the natural size, cropping the uv when larger".
  - "Panel.frame has a border and no background".
  - Edits in test_input:
    - `:135` "Button measures label plus padding and lays the label out in its content box" becomes "Button measures its text plus padding and paints it in its content box". Keep the two bounds assertions. Replace the `children()` lines with `CHECK(b.children().empty())` and a check that the first glyph quad's x is `b.bounds().x + 12` (MonoTestFont has no bearing).
    - `:153` "clicking on the Button's label text lands on the Button" clicks `b.bounds().center()` instead of `b.children()[0]->bounds().center()`.
    - `:161` (the foreground-follows-state test) stays as it is. Task 5 adds no duplicate.
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `wb::Spacer`.
- [ ] **Step 3: Implement** as specified. Delete `ButtonLabel` and `Button::label_`.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build --output-on-failure`. `ctest -R example_` still passes, because the examples only use `add<Button>(text)`.
- [ ] **Step 5: Commit.** `feat(core): Button draws its own text and lays out icon children; Spacer, Separator, Image, Panel.frame`

---

### Task 6: Checkbox and Radio

**Files:**
- Create: `src/core/toggles.cpp`
- Modify: `include/widgetbox/widgets.hpp`, `include/widgetbox/widget.hpp` (`protected: void setCheckedState(bool)`), `src/core/themes_builtin.cpp`, `CMakeLists.txt`
- Test: `tests/core/test_toggles.cpp`

**Interfaces:**
- Produces:
  - `class Checkbox : public Widget`:
    - `explicit Checkbox(std::string text, bool checked = false)`.
    - `Checkbox& setChecked(bool)` sets the Checked state and emits nothing. Also `bool checked() const`, `Checkbox& setText(std::string)`, `const std::string& text() const`, `Checkbox& onToggle(std::function<void(bool)>)`, `Signal<bool> toggled;`.
    - `activate()` flips the state and emits `toggled(newValue)`. It is focusable, with `Role::Checkbox` and parts `{"indicator"}`.
    - Layout: a 16x16 indicator, an 8-unit gap, then the text. Measure = `{16 + 8 + textW, max(16, textH)}` + padding.
    - The check mark is `strokePolyline({(4, 8.5), (7, 11.5), (12, 5)})` relative to the indicator, width 2, in the part's foreground, drawn only while checked.
  - `class Radio : public Widget`:
    - The same API, with `Radio& setChecked(bool)` and `Role::Radio`.
    - Its group is the Radio siblings under the same parent.
    - `setChecked(true)` unchecks the checked sibling, with no signals.
    - `activate()` on an unchecked radio checks it, emits `toggled(false)` on the sibling it unchecked, then `toggled(true)` on itself. On a checked radio it does nothing.
    - The indicator is a 16 circle (part radius) with a 6-diameter dot in the part's foreground while checked.
  - Built-in rules (state names from WidgetState):
    - `Checkbox` and `Radio`: `{background transparent, foreground text, padding {0, 2, 0, 2}}`; `:disabled {foreground textMuted}`.
    - `Checkbox::indicator`: `{background palette.background, border palette.border, borderWidth 1, radius radiusSm, foreground onPrimary, transitionSeconds}`; `:hover {border textMuted}`; `:checked {background primary, border primary}`; `:pressed {backgroundMix pressMix}`.
    - `Radio::indicator`: the same, with `radius 8`.

- [ ] **Step 1: Write the failing tests:**
  - "clicking a Checkbox toggles it and emits toggled with the new value": the sequence is `{true, false}` over two clicks.
  - "Space and gamepad A toggle a focused Checkbox".
  - "setChecked sets the Checked state without emitting".
  - "the indicator part follows the checked state": `partStyle(0).background == p.primary` when checked. Reach `partStyle` through a test subclass using `using Checkbox::partStyle;`.
  - "Checkbox paints a check mark only while checked": the vertex count rises when checked.
  - "checking a Radio unchecks only its siblings": radios in two Columns are independent, and `toggled` gives `false` then `true` in that order.
  - "activating a checked Radio does nothing".
  - "a Checkbox that removes its panel from toggled is safe" (run under ASan in Step 4).
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `wb::Checkbox`.
- [ ] **Step 3: Implement** as specified, using the `widget_text` helpers.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "Checkbox|Radio" --output-on-failure`, the same with `build-asan`, then the whole suite.
- [ ] **Step 5: Commit.** `feat(core): Checkbox and Radio with styled indicator parts`

---

### Task 7: Slider and ProgressBar

**Files:**
- Create: `src/core/range_widgets.cpp`
- Modify: `include/widgetbox/widgets.hpp`, `src/core/themes_builtin.cpp`, `CMakeLists.txt`
- Test: `tests/core/test_range.cpp`

**Interfaces:**
- Produces:
  - `class Slider : public Widget`:
    - `Slider(float min = 0, float max = 1, float value = 0)`.
    - `Slider& setRange(float min, float max)`: non-finite input is ignored, and reversed bounds are swapped.
    - `Slider& setValue(float)`: NaN is ignored; the value is clamped and snapped; it emits nothing.
    - `float value() const`, `minimum() const`, `maximum() const`, `Slider& setStep(float)` (0 means continuous), `Slider& onChange(std::function<void(float)>)`, `Signal<float> changed;`.
    - It is focusable, with `Role::Slider` and parts `{"track", "fill", "thumb"}`.
    - Geometry: it measures `{160, 20}` + padding. The track is 4 high and vertically centred. The thumb is a 16 circle whose centre spans `[content.x + 8, content.x + content.w - 8]`.
    - Pointer: a button-0 Down anywhere sets the value from x and captures. A Move while captured follows the pointer. Both return true, so a parent ScrollArea never takes the drag.
    - Keys: Left/Right and D-pad left/right step by `step > 0 ? step : (max - min) / 100`. PageUp/PageDown step 10 times that. Home/End go to min/max. Up/Down are not consumed.
    - `changed` fires only on user input that changes the value.
  - `class ProgressBar : public Widget`:
    - `ProgressBar& setValue(float fraction)` (clamped to [0, 1], NaN ignored) and `float value() const`.
    - Parts `{"fill"}`, `Role::ProgressBar`.
    - It measures `{160, 6}`. The fill is `{content.x, content.y, content.w * value, content.h}` in the part's background with the part's radius.
  - Built-in rules:
    - `Slider::track {background surfaceRaised, radius 2}`.
    - `Slider::fill {background primary, radius 2}`, and `Slider::fill:disabled {background textMuted}`.
    - `Slider::thumb {background white, border palette.border, borderWidth 1, radius 8, shadow elevation1}`.
    - `ProgressBar {background surfaceRaised, radius 3}`.
    - `ProgressBar::fill {background primary, radius 3}`.

- [ ] **Step 1: Write the failing tests:**
  - "pressing on the track jumps the value and dragging follows the pointer": a Slider over 0..100 placed at x 0..216 (track centres 8..208). Down at x 108 gives 50. A Move to 208 gives 100, and a Move to 400 still gives 100.
  - "keyboard and D-pad step the focused slider while Up and Down still navigate": Right gives +1 and PageUp gives +10. Down moves focus to the Button below.
  - "step snaps values": with step 10, `setValue(14)` gives 10, and a drag to 56 % gives 60.
  - "changed fires only for user changes that change the value".
  - "setRange swaps reversed bounds and ignores NaN".
  - "ProgressBar fill width follows the value and clamps": values 0.25, 1.5 and NaN give 40, 160 and 160 for a 160-wide content box.
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `wb::Slider`.
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "Slider|ProgressBar|step|track" --output-on-failure`.
- [ ] **Step 5: Commit.** `feat(core): Slider and ProgressBar`

---

### Task 8: ScrollArea

**Files:**
- Create: `include/widgetbox/scroll_area.hpp`, `src/core/scroll_area.cpp`
- Modify: `include/widgetbox/widget.hpp` (`scrollIntoView`, `reveal`), `src/core/focus.cpp` (calls `scrollIntoView` after keyboard and gamepad navigation), `src/core/themes_builtin.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`
- Test: `tests/core/test_scroll_area.cpp`

**Interfaces:**
- Consumes: `visibleBounds`, `capturePointer` and hover refresh (Task 3); Popup auto-close (Task 4).
- Produces:
  - `void Widget::scrollIntoView()`: walks up the ancestors, calling `protected: virtual bool reveal(Rect windowRect)` (default false) with the widget's bounds.
  - `class ScrollArea : public BoxLayout` (vertical, like Panel):
    - `ScrollArea& setDirections(bool horizontal, bool vertical)` (default `false, true`) and `ScrollArea& setSpacing(float)`.
    - `Vec2 scrollOffset() const` and `ScrollArea& setScrollOffset(Vec2)`, clamped to `[0, content - viewport]` per axis and applied at the next layout. Also `Size contentSize() const`, `Size viewportSize() const`, `Signal<Vec2> scrolled;`.
    - It clips its children and is hit-test visible. Its `measure` is the content measure clamped to `available`, so it can stretch. typeName `"ScrollArea"`, `Role::ScrollArea`, parts `{"thumb"}`.
  - Constants: `kWheelStep = 48`, `kTouchSlop = 8`, scrollbar thickness 6, inset 2, minimum thumb length 24.
    - The thumb length is `max(24, viewport * viewport / content)`.
    - The scrollbars are drawn over the content, only on an overflowing axis.
  - Behaviour is as in Decisions. `reveal` scrolls the minimum that brings the rect inside the viewport, aligning its top or left when it is larger than the viewport.
  - `ScrollArea& scrollToChild(Widget& descendant)` reveals now when the descendant has been laid out. It also stores the request: a `Widget*` cleared by a `ScopedConnection` on the descendant's `destroyed`. The request is applied once more right after the next arrange, which Dropdown needs on its first open, before the list has ever been arranged.
  - Built-in rules: `ScrollArea::thumb {background textMuted with alpha 0x80, radius 3}` and `ScrollArea::thumb:hover {alpha 0xB3}`.

- [ ] **Step 1: Write the failing tests:**
  - "wheel scrolls content taller than the viewport and clamps at the ends": viewport 100, content 300. One notch down (`delta.y = -1`) gives offset 48. Ten notches give 200.
  - "a wheel at the limit bubbles to an outer ScrollArea".
  - "children are offset by the scroll and painting pushes the viewport clip".
  - "clicks on a child's scrolled-out part do not reach it".
  - "a touch drag beyond the slop pans and cancels the child's press": touch Down on a Button at y 50, then Move to y 30. The offset is 20, the button is not Pressed, and after Up `clicks == 0`.
  - "a touch movement within the slop still clicks" (a Move of 5).
  - "a Slider keeps its horizontal touch drag inside a ScrollArea".
  - "the mouse drags the scrollbar thumb proportionally and never drags content".
  - "Tab to a clipped child scrolls it into view": with 10 Buttons each 40 high and a viewport of 100, the 5th focused button's bottom equals the viewport bottom.
  - "hover follows content moved by scrolling".
  - "a popup anchored inside a ScrollArea closes when its anchor scrolls out".
  - "PageDown and End scroll when they bubble unhandled".
  - "scrollToChild before the first arrange reveals the child after it".
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `widgetbox/scroll_area.hpp`.
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "scroll|ScrollArea|slop|wheel" --output-on-failure`, then `build-asan`.
- [ ] **Step 5: Commit.** `feat(core): ScrollArea with clipping, wheel chaining, touch pan, scrollbars and scroll-into-view`

---

### Task 9: Dropdown and Tooltip

**Files:**
- Create: `src/core/dropdown.cpp`
- Modify: `include/widgetbox/widgets.hpp`, `include/widgetbox/widget.hpp` (`setTooltip`, `tooltip`), `include/widgetbox/context.hpp` (Window tooltip state), `src/core/popup.cpp` (internal `detail::TooltipPopup`, typeName `"Tooltip"`), `src/core/input.cpp` (tooltip timer on hover changes; hide on Down and scroll), `src/core/focus.cpp` (hide on key-down), `src/core/themes_builtin.cpp`, `CMakeLists.txt`
- Test: `tests/core/test_dropdown.cpp`, `tests/core/test_tooltip.cpp`

**Interfaces:**
- Consumes: Popup (Task 4), ScrollArea (Task 8).
- Produces:
  - `class Dropdown : public Widget`:
    - `explicit Dropdown(std::vector<std::string> items = {})`.
    - `Dropdown& setItems(std::vector<std::string>)` (clears the selection), `const std::vector<std::string>& items() const`.
    - `Dropdown& setSelected(int)` (out of range means -1), `int selected() const`, `std::string_view selectedText() const`.
    - `Dropdown& setPlaceholder(std::string)`, `void open()`, `void close()`, `bool isOpen() const`, `Dropdown& onChange(std::function<void(int)>)`, `Signal<int> changed;`.
    - It is focusable, with `Role::Dropdown` and parts `{"arrow"}`.
    - The arrow is a 10x6 chevron (`strokePolyline`, width 1.5), right-aligned in the right padding.
    - **Lifetime** (Decisions, "Overlay ownership and lifetime"):
      - The Popup is created in `window()->overlay()` on the first `open()`.
      - Dropdown holds `Popup* popup_`, which the member `ScopedConnection popupGone_` on `popup_->destroyed` clears.
      - `~Dropdown` calls `popup_->remove()` when `popup_` is set; the removal is deferred.
      - Items connect nothing to the Dropdown: an item's activation finds its Dropdown through the popup's anchor.
    - The popup has `setMatchAnchorWidth(true)`, `layout().maxSize.h = 320`, and one ScrollArea of `DropdownItem`s (internal, typeName `"DropdownItem"`, focusable, Checked when selected).
    - **Opening:** opened by keyboard or gamepad (`focusVisible`), focus moves to the selected item (or the first), and the list's `scrollToChild(item)` reveals it after the popup's first arrange (Task 8).
    - **In the list:** Up/Down and the D-pad move focus between items and are consumed. Enter, Space, A or a click choose: select, close, focus the Dropdown, and emit `changed` if the index differs.
  - `Widget& setTooltip(std::string)`, `const std::string& tooltip() const`.
  - Window tooltip behaviour (`kTooltipDelay = 0.5`, maximum width 320):
    - A hover change by a mouse or pen owner cancels the pending timer, hides the tooltip, and starts a timer if the new hover has a tooltip on itself or an ancestor.
    - When the timer fires and the hover is unchanged, it opens below the hovered widget with `Align::Center`.
    - It hides on any pointer Down, scroll or key-down. Every hide, and Window teardown, cancels the pending timer (`Window::tooltipTimer_`).
    - `detail::TooltipPopup` paints its wrapped text itself. It has no children, and it is not hit-test visible.
    - `onSubtreeUnavailable` clears the tooltip pointer and the hovered-tooltip source when they are inside the subtree.
  - Built-in rules:
    - `Dropdown`: the same as `Button`'s base, but `padding {12, 6, 32, 6}`, with `:hover`/`:pressed` mixes and `:disabled {foreground textMuted}`.
    - `Dropdown::arrow {foreground textMuted}`.
    - `Popup {background surfaceRaised, border palette.border, borderWidth 1, radius radiusMd, padding all(4), shadow elevation2}`.
    - `DropdownItem {background transparent, padding {8, 5, 8, 5}, radius radiusSm, transitionSeconds}`; `:hover` and `:focus {background primary with alpha 0x33}`; `:checked {foreground primary}`.
    - `Tooltip {background surfaceRaised, foreground text, border palette.border, borderWidth 1, radius radiusSm, padding {8, 4, 8, 4}, shadow elevation2, fontSize 12}`.

- [ ] **Step 1: Write the failing tests:**
  - test_dropdown:
    - "clicking a Dropdown opens one item per entry below it with the selected one Checked".
    - "choosing an item selects it, closes the list and emits changed once".
    - "choosing the selected item emits nothing".
    - "Enter opens with focus on the selected item, Down moves, Enter chooses and focus returns".
    - "Escape and gamepad B close without changing the selection".
    - "a long list scrolls inside a popup that stays inside the window": 50 items in a 300-high window. The popup's height is <= 300 - 2 * 4, and the last item can be reached with the wheel.
    - "destroying an open Dropdown removes its popup", both directly (`remove()` outside dispatch) and deferred (from a click handler). It is clean under ASan.
    - "removing the popup directly leaves the Dropdown usable": `open()` creates a new one.
    - "removing a Dropdown from its changed handler while its list is open is safe" (ASan).
    - "setSelected out of range and setItems clear the selection".
  - test_tooltip:
    - "a tooltip appears after 0.5 s of mouse hover and not before": `update(0.49)` leaves it closed; `update(0.02)` opens it, and it is centred below the widget.
    - "moving to another widget, pressing, scrolling or a key-down hides the tooltip".
    - "touch hover never shows a tooltip".
    - "the nearest ancestor's tooltip text is used".
    - "a shown tooltip never takes hover or clicks".
    - "destroying the window with a pending tooltip, then update(1), is safe" (ASan).
    - "removing the hovered widget while its tooltip shows hides it safely".
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `wb::Dropdown`.
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "Dropdown|tooltip|item" --output-on-failure`, then `build-asan` with the same filter.
- [ ] **Step 5: Commit.** `feat(core): Dropdown with a scrolling popup list, hover tooltips`

---

### Task 10: Text layer: caret stops, tab stops, atlas generation, adaptive page limit

**Files:**
- Modify:
  - headers: `include/widgetbox/font.hpp`, `include/widgetbox/text.hpp`, `include/widgetbox/detail/text_layout.hpp` (tab comment)
  - core: `src/core/mono_test_font.cpp`, `src/core/text_layout.cpp`
  - text: `src/text/font_system.cpp`, `src/text/shaper.cpp` and `src/text/shaper.hpp` (the tab advance lives in `spaceGlyph(..., bool tab)`, about `shaper.cpp:212-241`), `src/text/layout.cpp`/`.hpp`, `src/text/glyph_atlas.cpp`, `src/text/glyph_cache.cpp`
  - tests: `tests/core/test_paint.cpp` (the two `Wide` fakes implement `caretStops`; the Task 1 `Recorder` derives from MonoTestFont and needs nothing)
- Test: `tests/core/test_text_layout_core.cpp`, `tests/text/test_caret.cpp` (new), `tests/text/test_atlas.cpp`, `tests/text/test_text_layout.cpp`, `tests/text/test_text_render.cpp`

**Interfaces:**
- Produces (font.hpp):
  - `struct CaretStop { std::uint32_t byte; float x; };`
  - `virtual std::vector<CaretStop> FontProvider::caretStops(std::string_view utf8, std::string_view family, float size, float scale) = 0;`
    - Single line.
    - Stops are strictly ascending by byte. The first byte is 0 and the last is `utf8.size()`, and every stop is on a code-point boundary.
    - x is in layout units on the same origin as `shape()`'s dst, and includes trailing spaces and tabs.
    - In an RTL run, a cluster's stop is its right edge.
    - Empty text gives `{{0, 0}}`. An invalid scale gives stops whose x is 0.
  - `virtual std::uint64_t FontProvider::atlasGeneration() const { return 0; }`.
  - Implementations:
    - MonoTestFont: a stop at every code point.
    - FontSystem: cluster starts from `shapeLine`. Inside a cluster of k code points that are not marks (`hb_unicode_general_category` not Mn/Mc/Me, and not U+200D or U+FE00..U+FE0F), there are k stops, split evenly across the cluster's advance.
  - Tab stops (both providers, in `measure`, `shape` and `caretStops`): the next multiple of `4 * spaceAdvance` strictly greater than the pen x.
  - `std::size_t FontSystem::effectiveMaxPages() const`. `atlasGeneration()` increments on every eviction. `beginFrame()` raises the limit (cap `4 * maxPages`) instead of evicting when the previous frame alone touched more pages than the limit.

- [ ] **Step 1: Write the failing tests:**
  - core:
    - "MonoTestFont caret stops: one per code point at 0.6 * size": `"ab"` at size 10 gives `{0, 0}, {1, 6}, {2, 12}`. `"\xC3\xA9x"` gives bytes `{0, 2, 3}`.
    - "trailing spaces get caret stops": `"a  "` ends at x 18.
    - "a tab advances to the next four-cell stop": `"a\tb"` at size 10 gives stop x `0, 6, 24, 30`, and `measure` width 30.
    - Edit `test_text_layout_core.cpp:176` ("MonoTestFont: a tab is four blank cells ..."): rename it to "... a tab advances to the next four-cell stop ...", and expect `tab.size.w == 30` and `tab.dst[1].x == 24`.
    - Edit `tests/text/test_text_render.cpp:306-308`: with `a < 4 * space`, expect `adv("a\tb") == Approx(4 * space + b)` and `tab.size.w == std::ceil(4 * space + b)`.
  - text (`text: ` prefix, Inter):
    - "caret stops end at the line's advance": `"Hello"` gives 6 stops, the last x equals the sum of `shapeLine` advances, and x never decreases.
    - "interior and trailing spaces advance the caret" (`"a b "`).
    - "a base with a combining mark is one stop": `"e\xCC\x81x"` gives bytes `{0, 3, 4}`.
    - "an RTL word starts at its right edge" (the Hebrew test font): `stop[0].x > stop.back().x`.
    - "tabs align to four-space stops in shape, measure and caretStops".
    - "atlas generation increases exactly on eviction".
    - "a frame needing more pages than maxPages raises the limit instead of thrashing":
      - Options `{.pageSize = 64, .maxPages = 1}`.
      - Each of 3 identical frames draws glyphs at 40 px that need 3 pages.
      - After frame 3, `cachedGlyphCount()` equals its value after frame 2, `effectiveMaxPages() == 3`, and the generation is unchanged after frame 2.
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `CaretStop`.
- [ ] **Step 3: Implement** as specified. Update every comment that says "a tab is a blank four spaces wide (no tab stops yet)": in `text.hpp`, `font.hpp`, `shaper.hpp:39` and `detail/text_layout.hpp:17`.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "caret|tab|atlas|generation" --output-on-failure`. Then the whole suite, and `build-text-asan`.
- [ ] **Step 5: Commit.** `feat(text): caret stops for every cluster, real tab stops, atlas generation, adaptive page limit`

---

### Task 11: TextField editing

**Files:**
- Create: `include/widgetbox/text_field.hpp`, `src/core/text_field.cpp`
- Modify: `include/widgetbox/widget.hpp` (`virtual PlatformBackend::Cursor cursor() const` (default Arrow); `virtual std::optional<TextInputArea> textInputArea() const` (default nullopt)), `include/widgetbox/context.hpp` (`PlatformBackend* Context::platform() const`; Window sets the cursor on mouse/pen hover changes), `src/core/input.cpp`, `src/core/themes_builtin.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`
- Test: `tests/core/test_text_field.cpp`

**Interfaces:**
- Consumes: `caretStops` (Task 10), `Key::PageUp` (Task 3, not consumed by the field), ScrollArea (Task 8, for the touch tests).
- Produces:
  - `struct TextInputArea { Rect rect; float cursorX; };` in widget.hpp. Both are layout units: `rect` is window-relative, and `cursorX` is relative to `rect.x`.
  - `class TextField : public Widget`:
    - `explicit TextField(std::string text = {})`.
    - `TextField& setText(std::string)`: sanitised, caret to the end, no selection, history cleared, nothing emitted.
    - `const std::string& text() const`, `TextField& setPlaceholder(std::string)`.
    - `std::size_t caret() const`, `std::size_t anchor() const`, `TextField& setSelection(std::size_t anchor, std::size_t caret)` (each snapped to the nearest stop at or before it), `TextField& selectAll()`, `std::string_view selectedText() const`.
    - `TextField& onChange(std::function<void(const std::string&)>)`, `Signal<const std::string&> changed;`, `TextField& onSubmit(std::function<void(const std::string&)>)`, `Signal<const std::string&> submitted;`.
    - `focusable()`; `acceptsTextInput()` returns `enabled()`; `cursor()` returns `IBeam`; `textInputArea()` gives the content box and the caret x. `Role::TextField`, typeName `"TextField"`.
  - Measure: `{160, lineHeight}` + padding (160 is the content width). The editing model, the touch rule and the constants are as in Decisions.
  - The caret timer is a `TimerId` member. It is cancelled on blur and in `~TextField`.
  - Built-in rules: `TextField {background palette.background, foreground text, border palette.border, borderWidth 1, radius radiusSm, padding {8, 6, 8, 6}, transitionSeconds}`; `:hover {border textMuted}`; `:focus {border primary}`; `:disabled {foreground textMuted}`. The placeholder uses `palette.textMuted`.

- [ ] **Step 1: Write the failing tests** (MonoTestFont at size 14: 8.4 per code point; FakePlatform for the clipboard):
  - "typing inserts at the caret and emits changed".
  - "typing replaces the selection".
  - "Backspace and Delete remove one caret stop or the selection".
  - "a multi-byte character is deleted whole": `"a\xC3\xA9"` with Backspace gives `"a"`.
  - "Left and Right move by stop, Shift extends, Home and End jump".
  - "shortcut Left, Right and Backspace work on words", with ctrl and again with super.
  - "select all, copy, cut and paste use the platform clipboard".
  - "pasted newlines become spaces and invalid UTF-8 becomes U+FFFD": pasting `"a\r\nb"` gives `"a  b"`, and `setText("x\xFFy")` gives `"x\xEF\xBF\xBDy"`.
  - "undo reverts a run of typing in one step and redo restores it".
  - "Enter emits submitted and inserts nothing".
  - "clicking places the caret at the nearest stop and dragging selects": content at x 8. A click at `8 + 8.4 * 2 + 3` gives caret 2, and at `+ 5` gives 3.
  - "double-click selects a word".
  - "Tab focus selects all and a click does not".
  - "the text scrolls to keep the caret visible": 100 characters in a 160-wide field; at the end the caret's x is inside the content box; Home scrolls back to 0.
  - "the caret blinks every 0.53 s while focused and shows again on input".
  - "focusing a TextField starts text input and a disabled one ignores text": FakePlatform `textInput` is `{(id, true)}`.
  - "hovering a TextField sets the IBeam cursor and leaving restores Arrow".
  - "Escape, Tab, Up and Down are not consumed".
  - "destroying a focused TextField cancels its caret timer": remove it, then `update(1)` is clean under ASan, and `ctx.timeUntilNextTimer()` is nullopt.
  - "a touch drag on an unfocused TextField in a ScrollArea pans": the offset changes and no text is selected.
  - "a touch drag on a focused TextField moves the caret without selecting or panning".
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `widgetbox/text_field.hpp`.
- [ ] **Step 3: Implement** as specified. Cache the stops per (text, family, size, scale); never cache GlyphRuns.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "TextField|caret|clipboard|undo" --output-on-failure`. Then `build-asan` and the whole suite.
- [ ] **Step 5: Commit.** `feat(core): single-line TextField with selection, clipboard, undo and caret-stop navigation`

---

### Task 12: IME composition, caret rectangle, SDL wiring, docs and dispositions

**Files:**
- Modify:
  - core: `include/widgetbox/event.hpp`, `include/widgetbox/backend.hpp`, `include/widgetbox/context.hpp`, `src/core/context.cpp`, `src/core/focus.cpp`, `src/core/backend.cpp` (`setPlatform` resets `sentArea_`), `src/core/text_field.cpp`
  - sdl3: `include/widgetbox/sdl3.hpp`, `src/sdl3/events.cpp`, `src/sdl3/platform.cpp`, `src/sdl3/app.cpp`
  - tests: `tests/core/test_support.hpp` (FakePlatform records `setTextInputArea`), `tests/mobile/smoke_app.cpp`
  - docs: `README.md`, `docs/guides/mobile.md` (section 7), `docs/superpowers/notes/2026-10-21-layer1a-followups.md`
- Test: `tests/core/test_ime.cpp`, `tests/sdl3/test_events.cpp`, `tests/sdl3/test_platform.cpp`

**Interfaces:**
- Consumes: TextField and `textInputArea()` (Task 11).
- Produces:
  - `struct TextEditingEvent { std::string utf8; int cursor = -1; int length = -1; };` is appended to the `Event` variant and routed like `TextInputEvent` (to the focused widget).
  - `virtual void PlatformBackend::setTextInputArea(WindowId, Rect areaLogical, float cursorOffset) {}`. Unknown ids are ignored.
  - Window, private: `std::optional<TextInputArea> sentArea_`. After layout, `update()` sends as described in Decisions. The value is reset when text input stops and on `setPlatform`.
  - TextField: `preedit_` and `preeditCursor_`. An empty `utf8` clears them, and so do blur and a `TextInputEvent` (which then inserts). `changed` never fires for a preedit.
  - sdl3:
    - `SDL_EVENT_TEXT_EDITING` becomes `TextEditingEvent{text, start, length}`.
    - `Platform::setTextInputArea` calls `SDL_SetTextInputArea` with the rect converted by the window's cached logical factor (the inverse of `toLogical`): x and y floored, w and h ceiled, cursor rounded.
    - `App` sets `SDL_HINT_IME_IMPLEMENTED_UI` to `"composition"` before `SDL_Init`.
  - The smoke app's `TextProbe` derives from `wb::TextField`. It keeps the `text=<text>` (from `changed`) and `probe back` markers, so `android_smoke.sh` is unchanged.

- [ ] **Step 1: Write the failing tests:**
  - test_ime:
    - "a TextEditingEvent shows the preedit at the caret without changing text": the glyph count is text + preedit, `text()` is unchanged, and `changed` is not emitted.
    - "committing after composition inserts the text and clears the preedit".
    - "blur clears the preedit".
    - "the caret rect is sent once after layout and again when the caret moves": with `userScale` 2, the recorded rect is twice the layout rect.
    - "no caret rect is sent while text input is inactive".
  - sdl3:
    - "text editing events carry the composition and its cursor".
    - "setTextInputArea converts to SDL window coordinates": `SDL_GetTextInputArea` returns the converted rect and cursor on `offscreen`.
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `wb::TextEditingEvent`.
- [ ] **Step 3: Implement** as specified. `sdl3.hpp` documents for embedded hosts: set `SDL_HINT_IME_IMPLEMENTED_UI=composition` to get inline composition.
- [ ] **Step 4: Verify on desktop.** Run `ctest --test-dir build --output-on-failure`, then `cmake -DJOB=default -DCC=gcc -DCXX=g++ -P tools/ci/run.cmake` and `cmake -DJOB=default -DCC=clang -DCXX=clang++ -P tools/ci/run.cmake`. All pass.
- [ ] **Step 5: Verify on the isolated Android emulator.** Run `cmake -DJOB=android -P tools/ci/run.cmake`. It must end in `[ci:android] passed`, with the smoke app's `text=` marker coming from the real TextField. This uses only its own AVD on port 5580: never touch emulator-5554, emulator-5556 or a physical device, and run no bare `adb`.
- [ ] **Step 6: Docs and dispositions.**
  - README: a "Widgets" section listing each widget with a 3-line snippet (Checkbox, Slider, TextField, Dropdown, ScrollArea), and "Popups and tooltips" noting that popups stay inside their window.
  - Mobile guide section 7: the caret rect.
  - In the notes file, append "-> 1e-1 Task N" to each item per the table below, and "-> 1e-2" where 1e-2 owns it.
- [ ] **Step 7: Commit.** `feat: IME composition and caret rectangle for TextField; SDL wiring; widget docs`

---

## Follow-up disposition (1e-1)

| Item (source) | Where |
|---|---|
| Widget list: Label, Button, Checkbox, Radio, Slider, ProgressBar, TextField, Dropdown/ComboBox, ScrollArea, Image, Panel/Frame, Spacer/Separator, Tooltip (spec §7) | Tasks 5-9 and 11. Frame is `Panel.frame`. |
| "Dropdown/ComboBox": an editable ComboBox (spec §7; pre-flight finding 18) | Accepted as Layer 2. The select-only Dropdown (Task 9) meets Layer 1. |
| Gamepad focus navigation (spec §7 input) | Already met by 1a (D-pad and A). Task 4 adds B to close popups; Task 7 adds D-pad on Slider. Sticks and focus maps: Layer 3. |
| Must fix: `Button::label_` dangles; extra Button children never arranged (notes 1e) | Task 5 (no internal child; children laid out before the text) |
| Must fix with ScrollArea: inside tests ignore ancestor clips; hover not recomputed after hide, disable or move (notes 1e) | Task 3 (`visibleBounds`, hover refresh), Task 8 (tests with ScrollArea) |
| Relative state-modifier model, before the grammar (notes 1e) | Task 1 (`ColorMix`); 1e-2 spells it `mix(color, pct)` |
| Focus ring into Style (notes 1e) | Task 1 (`FocusRing`) |
| Theme mutated after `setTheme` never re-resolves (notes 1e) | Task 1 (generations; `assign` for hot reload) |
| Containers hit-testable; overlays, popups, tooltips (notes 1e) | Task 3 (pass-through containers), Task 4 (overlay, Popup), Task 9 (Tooltip) |
| `nineSlice` atlas sub-regions (notes 1e; deferred from 1b) | Task 2 |
| Culling ignores shadow and focus-ring overflow (notes 1e) | Task 2 (`inkBounds`) |
| `LayoutParams::preferred` all-or-nothing (notes 1e) | Task 2 (`PreferredSize`) |
| TextField acceptsTextInput and caret rect / `SDL_SetTextInputArea` (notes 1e; 1d row) | Task 11 (`acceptsTextInput`), Task 12 (caret rect, SDL) |
| IME/composition-aware text field (spec §6.6) | Task 12 |
| Caret and hit-test API on FontProvider, not `measure(prefix)`; spaces, trailing spaces (notes 1b → 1e) | Task 10 (`caretStops`) |
| Real tab stops (notes 1b → 1e) | Task 10 |
| GlyphRun caches invalidated on eviction: generation counter (notes 1b → 1e) | Task 10 (`atlasGeneration`); no 1e widget caches runs |
| Adaptive `maxPages` (notes 1b → 1e) | Task 10 |
| Nine-slice tests: adjacent cells, shrink, fractional scales, ±1 px (notes 1b → 1e) | Task 2 |
| Painter test gaps: SdfText passthrough, A,B,A pages, short pages array (notes 1b → 1e) | Task 2 |
| `WidgetState \| int` asymmetric (notes 1b → 1e) | Task 1 |
| Font weights and styles via the theme (deferred from 1b → 1e) | Task 1 (`Style::fontFamily`; weights by family name). Real weight axes: out of scope (Layer 3). |
| Theme files with hot reload, CSS-like grammar, token references (spec §6.7.4) | 1e-2 |
| Image decoding (stb_image, nanosvg), host loader callback (spec §6.7.3) | 1e-2 |
| Theme switcher example update (spec §7 examples) | 1e-2 |
| Notes "Layer 2: editor kit" (reparent API, performance items) | Out of scope: Layer 2 |
| Notes "Later (Layer 4 ...)": Android activity re-creation | Out of scope: Layer 4 |
| Deferred from 1b: UAX #9, SDF/MSDF, UAX #14, colour emoji, shaped-run cache | Out of scope (Layers 2-3), unchanged |

## Revision log (pre-flight)

Findings from `.superpowers/sdd/2026-10-23-layer1e-widgets/preflight.md`:

| # | Change |
|---|---|
| 1 | Task 1's recording font is `Recorder : wb::MonoTestFont` (only `measure`/`shape` overridden); Task 10's Files note that it needs nothing. |
| 2 | The whole `Role` extension moved from Task 5 to Task 1. |
| 3 | Task 2's preferred-width test sets `crossAlign = Align::Start`; preferred stays a preference, not a cap. |
| 4 | Task 5 edits `test_input.cpp:135` (no `children()`; bounds and first glyph x = `b.x + 12`) and `:153` (clicks `b.bounds().center()`), and drops its duplicate of `:161`. |
| 5 | Button makes each laid-out child non-hit-testable; new test "clicking a Button's icon clicks the Button". |
| 6 | Hover refresh skips while the owner has any capture entry, live or dropped; Leave clears `hoverPos_`; `setHitTestVisible` moves out of line; `test_input.cpp:297` stays unchanged; new Leave test. |
| 7 | Task 10's Files add `shaper.cpp/.hpp`, `detail/text_layout.hpp` and `test_text_render.cpp`, and edit `test_text_layout_core.cpp:176` (30, 24) and `test_text_render.cpp:306-308`. |
| 8 | The overlay is in `updateStyles` and the `setTheme` snap. `themeSource()` lets a Popup inherit its anchor's scoped theme. New Task 4 test. |
| 9 | Three-step Window teardown (overlay children, root, overlay); `Popup::open` refuses a dying anchor or window. New test. |
| 10 | `onSubtreeUnavailable` purges the popup stack and the tooltip pointer. New tests (Escape after removal; removing the hovered tooltip source). |
| 11 | `ScopedConnection` members (`anchorGone_`, `popupGone_`, and `scrollToChild`'s), with cleanup in `~Dropdown`. New direct and deferred removal tests. |
| 12 | Tooltip timer cancelled on every hide and in Window teardown; caret timer cancelled on blur and in `~TextField`. New tests. |
| 13 | Auto-close only marks popups during arrange; `layoutWindows` closes them after the arrange loop. New test. |
| 14 | 1e-2 Task 1 adds `alpha(<color>, <percent>)`; Panel padding is a literal 12 (see the 1e-2 revision log). |
| 15 | `ColorMix` and `FocusRing` get defaulted `operator==` in Task 1; 1e-2 drops `FocusRing` from its list. |
| 16 | Task 12's Files add `src/core/backend.cpp`. |
| 17 | Task 2's coverage tests became edits of `test_painter.cpp:116,121,184`; the SdfText test was dropped (it is an added CHECK). |
| 18 | Accepted: the editable ComboBox is Layer 2 (Decisions, disposition table). |
| 19 | TextField: mouse and pen drag-select. A touch drag moves the caret only when the field was focused before the Down; otherwise the Moves bubble so a ScrollArea pans. Touch selection is Layer 4. New tests. |
| 20 | Parts animate on their own `transitionSeconds`; Task 4's Files wording fixed; TextField's 160 is the content width; braced lists rule in Global Constraints; keyboard-open Dropdown reveals through `ScrollArea::scrollToChild` after the first arrange. |
