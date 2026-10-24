# WidgetBox Layer 2a-1: Foundations (tree, layout, text cache, commands, undo, density) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The core APIs the rest of Layer 2 builds on: moving and inserting widgets, relayout limited to the changed subtree, a shaped-text cache, a full key set with cross-platform shortcuts, a command registry with scoped shortcuts, a general `UndoStack`, and the editor density theme preset. The chrome widgets (menus, toolbar, splitter, dialog, toasts) follow in **2a-2** (`2026-10-24-layer2a2-chrome.md`), which binds to everything here.

**Architecture:**
- **Tree:** `Widget::insert<T>(index, ...)` and `Widget::moveTo(parent, index)` move a live subtree, within a window or across windows of one Context, keeping or releasing per-window state by explicit rules. A `windowChanged` hook lets a widget move its overlay popups with it.
- **Layout:** each widget caches its last two measures and the rect it was last arranged in. `invalidateLayout()` marks the widget and its ancestors, so a pass re-measures only that path and re-arranges only children whose rect or subtree changed. A per-window layout epoch invalidates everything at once (theme, scale, font changes).
- **Text:** a `TextCache` in the Context memoises `shape` and `measure` by (provider, text, family, size, scale, options) and clears itself when the provider's atlas or font generation changes.
- **Commands:** `Key` gains letters, digits, F-keys and punctuation. `Shortcut` parses and prints shortcuts, with `Primary` meaning Ctrl, or Cmd on Apple. `Context::commands()` holds `Command`s and raw `KeyBinding`s, scoped to the application, a window or a widget subtree, and matched for every key-down the focused widget (if any) declined; `Fallback` bindings come last.
- **Undo:** `UndoStack` (do, undo, merge, macros, clean state), plus a binding that drives Undo and Redo commands.
- **Density:** five new layout tokens and three palette tokens (`success`, `warning`, `scrim`); the built-in rules read them, `themes::editorDark()`/`editorLight()` set them small, and `.wbtheme` files reach them through `@base editor-dark|editor-light` and `@tokens`.

**Tech Stack:** C++26 mode (common subset), CMake 4.4, Ninja, doctest 2.4.12, SDL 3.4.18, HarfBuzz 14.6.0, FreeType 2.14.3. Compilers: GCC 16.2, Clang 23, NDK r30.

**Spec:** `docs/superpowers/specs/2026-10-24-layer2-editor-kit-design.md` (§6 "2a", the Undo and Commands decisions, §7, §8), under `docs/superpowers/specs/2026-10-21-widgetbox-design.md` (still binding: §6.4 lifetime safety, §6.5 layout, §6.7 theming, §8 quality bar). Scope inputs: the "Layer 2" items in `docs/superpowers/notes/2026-10-21-layer1a-followups.md` (disposition table at the end of this plan covers 2a-1 and 2a-2).

## Global Constraints

- C++26 mode (`cxx_std_26`), only what GCC, Clang, MSVC, Apple Clang and NDK Clang all support. None of: static reflection, contracts, `std::execution`, `std::move_only_function`, `#embed`, `std::jthread`/`std::stop_token`, `std::expected`. iOS 15 also rules out `std::filesystem`, `std::format`, `std::print`, floating-point `std::from_chars`/`to_chars`, `std::atomic::wait`, `std::barrier` and `std::latch`, anywhere in library code.
- MIT licence. No new dependency.
- **Target:** everything in 2a-1 lives in `widgetbox::core`, because core input routing calls it (Decisions, "Target"). Do not add a `widgetbox::editor` target here.
- **Header defaults:** an unused parameter in a public-header default is written without a name (`windowChanged(Window* /*old*/)`), or `-Wextra -Werror` fails.
- `widgetbox::core` takes no SDL, GPU or OS calls. Only `src/sdl3/` touches SDL. Compile-time platform macros (`__APPLE__`) are allowed in core; runtime OS queries are not.
- Public headers are pure ASCII (CMake checks this). Non-ASCII text in `.cpp` files is written as `\u` escapes.
- Warnings-clean: `-Wall -Wextra -Wpedantic -Werror` on every target.
- The UI is single-threaded. Every handler runs inside a dispatch scope; a callback may remove any widget (its own included) or any command, and that must be safe (spec §6.4). Cross-object links are `ScopedConnection` members; timers are cancelled by their owner.
- Tests use doctest. Prefixes: core none, `text: `, `sdl3: `, `gpu: `. **Test names never contain `;`.** GPU tests (none planned) would use `LABELS gpu`, `RESOURCE_LOCK gpu` and `SKIP_RETURN_CODE 77`.
- **Theme rules:** any task that adds or changes a built-in rule in `src/core/themes_builtin.cpp` must, in the same task, add the same rule to `examples/theme_switcher/themes/widgets.wbtheme` (in `addRules` order) and every new (type, tag, part) triple to `kBuiltinTriples` in `tests/core/test_theme_file_examples.cpp`. The golden tests derive their triples from `Theme::selectors()` and fail otherwise.
- **Android:** device steps run only through `cmake -DJOB=android -P tools/ci/run.cmake` (its own emulator on port 5580). Never run a bare `adb`, and never touch emulator-5554, emulator-5556 or a phone.
- All sizes are layout units unless they say px. Performance claims are tested by counting calls, never by wall-clock time.
- Builds used below: `build` (GCC), `build-clang`, and the ASan build `build-text-asan`. ASan runs select tests by source file (`build-text-asan/tests/widgetbox_core_tests -sf "*test_a.cpp,*test_b.cpp"`) or run `ctest --test-dir build-text-asan -R widgetbox_core_all`: `ctest -R` matches TEST_CASE names, which skips most new tests.

## Review Focus

1. **A shortcut letter typed into a text field.** With a plain `F` or `Insert` shortcut registered, typing in a TextField must type, not trigger. Test: Task 5, "a plain-key shortcut does not fire while a text field is focused".
2. **A widget moved while it holds a pointer capture** (a tab reordered mid-drag). The drag continues and its release still counts. Test: Task 1, "moveTo keeps focus and a pointer capture within the same window".
3. **A command removed, or a scope widget destroyed, while something still refers to it.** Nothing dangles; the binding stops matching. Tests: Task 5, "removing a command from its own triggered handler is safe" and "a binding scoped to a destroyed widget never fires".
4. **A global change the measure cache cannot see** (a font added, a DPI change, a scoped theme swap). Everything re-measures on the next update. Tests: Task 2, "setDpiScale, setUserScale, setTheme and setFontProvider re-measure every widget" and "a fonts generation change re-lays out on the next update".
5. **Atlas eviction while runs are cached.** No stale glyph data is drawn. Test: Task 3, "an atlas generation change reshapes everything once".

---

## Decisions

- **Staging (this plan and 2a-2).** 2a has 15 tasks, so it is split. 2a-1 (7 tasks) is the core and services and is usable on its own: shortcuts trigger commands with no menu, the UndoStack drives commands, and the density preset restyles Layer 1 widgets. 2a-2 (8 tasks) adds the chrome widgets on top.
- **UndoStack is in 2a** (the design names it without a stage). It depends on nothing but `Command`, the editor chrome binds Undo and Redo to it from the first menu, and 2d's inspector transactions need its macros, so it must exist before 2d.
- **Moving widgets.**
  - `insert<T>(index, args...)` constructs at `index` (clamped to the end). `moveTo(newParent, index)` moves a live subtree; `index` is the position among `newParent`'s children after the move, clamped. Moving to the same parent reorders. Children order is paint, hit-test and Tab order.
  - `moveTo` is immediate, also while dispatching. A pointer event being bubbled continues along the widget's **new** ancestors.
  - **Same window:** focus, hover, pointer captures, popups anchored inside and pending `afterLayout` requests are kept. Both parents' layouts are invalidated.
  - **Another window of the same Context:** `moveTo` first closes, with `Popup::close()`, every open popup of the old window that lies in the subtree or is anchored in it, so `closed` fires inside the move's DispatchGuard and focus returns while the anchor is still in the old window. Then the old window runs its normal unavailable path for the subtree (blurred fires, hover and captures drop, the tooltip hides). Because `blurred` is user code, `moveTo` then re-checks the refusal conditions below and that `parent()` is unchanged, and returns `false` if either failed. Pending `afterLayout` requests move to the new window. Then `windowChanged(old)` runs on every widget of the subtree, top-down, in a dispatch scope; it may move other widgets, and sees only closed popups (Dropdown moves its closed list popup into the new overlay). The overlay's "anchor in another window" mark becomes a debug assert.
  - It returns `false` and changes nothing when this widget, `newParent` or an ancestor of either is dying or awaiting a deferred removal. It throws `std::logic_error` for a widget with no parent (a window root, an overlay, a detached top), a `newParent` that is this widget or inside it, a widget or `newParent` that is not in a window of the same Context (a detached tree never sees `destroyed`, so `Popup::anchorGone_`, `Dropdown::popupGone_` and scope links would dangle: OD §6.4), and a nested `moveTo` of a widget that is already mid-move.
  - Styles need no extra work: the next style pass sees a different `const Theme*` and snaps (1e-1 generations).
  - There is no `detach()` returning a `unique_ptr`. Widgets outside a window tree never get `destroyed`, so 2c parks panels by moving them into a hidden holder inside a window.
- **Relayout limited to the changed subtree** (notes: "any invalidation re-lays out the whole window").
  - `Widget::measureCached(Size)` returns `measure(available)` from a two-entry cache (keys compared exactly, NaN normalised to +inf). `Widget::arrangeCached(Rect)` calls `arrange(r)` unless `r` equals the rect of the last arrange and nothing in the subtree was invalidated since. Every layout container in `src/core` calls these for children, including `RootWidget::arrange` and `arrangeCanvasChild` (so Canvas and the Overlay's non-popup children are cached); only `Popup::place` and the `Window` roots keep calling `arrange` directly (`layoutWindows` calls `root->arrange(contentRect())`; popups follow anchors every pass). A user container that calls `measure`/`arrange` directly still works, uncached.
  - `invalidateLayout()` marks the widget measure-stale and arrange-stale and walks **every** ancestor (no early stop: a hidden child may be stale under a fresh parent) marking them the same, then sets the window's `layoutDirty_` as today.
  - Caches also store the window's `layoutEpoch()`; a different epoch is a miss. Epochs are drawn from one counter per Context, so no two windows ever share a value, and a cross-window `moveTo` also calls `invalidateLayoutTree()` on the moved widget (its caches came from another window). The epoch increases on `Context::setTheme`, `setUserScale`, `setFontProvider`, `Window::setDpiScale`, and when `layoutWindows` sees the provider's `fontsGeneration()` change (which also closes the follow-up "`FontSystem::addFont` does not request a relayout": a change marks every window dirty and requests a redraw). `Widget::setTheme` (scoped) marks its whole subtree stale.
  - `translateChildren` shifts the stored arrange rects with the bounds, so a scrolled ScrollArea's children are not re-arranged by an unrelated change.
  - **Contract for `measure()` overrides:** no side effect that paint relies on. A widget that records state in `measure()` records it again in `arrange()`. TooltipPopup's `wrapWidth_` moves to `arrange()`; Dropdown's measured-width cache stays (it is keyed on its own inputs).
- **Grid row weights** (notes, 1e-2 final review) fold into the layout task: `Grid::setRows(std::vector<float>)`. Rows default to weight 0 (content-sized, today's behaviour); rows with weight > 0 share the height left after content rows and spacing, by weight.
- **Cheaper focus collection and signals** (notes "Layer 2 performance").
  - Each widget gets a `pendingRemoval_` flag, set by `Context::deferRemove` and cleared by the flush. `removalPending(w)` walks ancestors checking the flag (O(depth), no list scan). `collectFocusable` passes "an ancestor is pending" down instead of asking per node.
  - `Signal::connect` compacts only when the slot vector reached a threshold (start 8, then twice the live count after each compaction), so connect is amortised O(1). Emit still compacts at the end of the outermost emit. A `friend struct TestAccess` exposes the raw slot count and a compaction counter to the test.
- **Shaped-text cache.** `TextCache` lives in `widgetbox::core` (`Context::textCache()`), so later stages (data views, TextEdit) reuse it. LRU, default capacity 4096 entries. It remembers the provider address, `atlasGeneration()` and `fontsGeneration()` of its content and clears everything when any differs at a lookup; `setFontProvider` clears it too (an address can be reused). `shape` returns `std::shared_ptr<const GlyphRun>`, valid after eviction. `detail::measureText`, `detail::paintText` and TextField's run go through it; `caretStops` is not cached (TextField caches its stops).
- **Keys.** `Key` keeps its values and appends: `B D E F G H I J K L M N O P Q R S T U W Y`, `Num0`..`Num9`, `F1`..`F12`, `Insert`, `Minus`, `Equals`, `LeftBracket`, `RightBracket`, `Backslash`, `Semicolon`, `Apostrophe`, `Comma`, `Period`, `Slash`, `Grave`, `Menu` (the context-menu key). SDL maps them from keycodes (layout-aware, as today).
- **Shortcuts.**
  - Grammar: `Mod+Mod+Key`, case-insensitive. Modifiers: `Primary`, `Ctrl` (alias `Control`), `Alt` (alias `Option`), `Shift`, `Super` (aliases `Cmd`, `Meta`, `Win`; always the real key). Key names: `A`-`Z`, `0`-`9`, `F1`-`F12`, `Enter`, `Escape` (alias `Esc`), `Tab`, `Space`, `Backspace`, `Delete` (alias `Del`), `Insert` (alias `Ins`), `Home`, `End`, `PageUp`, `PageDown`, `Left`, `Right`, `Up`, `Down`, `Menu`, and `-` `=` `[` `]` `\` `;` `'` `,` `.` `/` `` ` ``. A repeated modifier, an unknown name or a missing key is invalid (`nullopt`).
  - `Primary` is Ctrl, or Cmd (`super`) when `Context::appleModifiers()` is true. That defaults to `#ifdef __APPLE__` and is settable (tests, a host that knows better). Matching is exact on all four modifiers after resolving `Primary`.
  - Display: off Apple, `Ctrl+Alt+Shift+Super+Key`, keys as `Del`, `Ins`, `Esc`, `PgUp`, `PgDn`, `Enter`, `Backspace`, `Space`, `Tab`, arrows as words, punctuation as the character. On Apple, the Apple order and symbols with no separators: U+2303 (Ctrl), U+2325 (Option), U+21E7 (Shift), U+2318 (Cmd), then the key name as off Apple. A text test checks that the embedded default face has those four glyphs; if it lacks any, the Apple form falls back to `Ctrl+Option+Shift+Cmd+Key` words and the test asserts that instead.
- **Commands and bindings.**
  - `CommandRegistry` holds `Command`s (id, label, shortcut, scope, enabled, checkable, checked, radio group, icon, auto-repeat, updater) and raw `KeyBinding`s (shortcut, scope, `std::function<bool()>` handler, priority `Normal` or `Fallback`). A command's shortcut is a normal binding the command owns.
  - `KeyBinding` holds a weak handle, like `Connection`: `disconnect` or destruction after the registry or Context is gone is a no-op. It is default-constructible (inactive). `bindKey` is `[[nodiscard]]` (a dropped result would unbind at once).
  - **Label markup:** in `Command::label()`, `&` marks a mnemonic and `&&` is a literal `&`. `Command::plainLabel()` strips the marks. Anything that shows a label without mnemonics (tooltips) uses `plainLabel()`.
  - Commands are `std::shared_ptr` inside the registry (`enable_shared_from_this`): `trigger()` keeps its command alive, so a handler may `remove()` it. UI that shows a command keeps a `Command*` plus a `ScopedConnection` on `Command::removed`.
  - **Scopes:** `Application` (any window of the Context), `Window`, `Widget` (fires only while focus is that widget or inside it; "inside" follows parents and continues through a Popup's anchor, as `theme()` does, so a panel's shortcut still works while a dropdown opened from it has focus). A scope widget or window that is destroyed makes the binding inert (it never fires again) and the command's `scope().widget`/`.window` read null (`kind` is kept). `ShortcutScope::of(w)` for a widget with no window throws `std::logic_error` in `bindKey` and `setScope`, so with `moveTo`'s rule a scope widget can never leave the windows.
  - **Routing**, for every unconsumed key-down, whether or not a widget has focus (after the focused widget and its ancestors declined it, when there is one) and, except for the built-in keys below, before Tab and arrow navigation: widget-scoped bindings from the focused widget outward (innermost first), then window-scoped, then application-scoped; within one level the most recently registered first. `Fallback` bindings are tried after every normal binding at every level, in the same order among themselves (2a-2's menu mnemonics and F10 use them, so a user's Alt+F command wins). A command binding first runs the command's updater, and is skipped when the command is disabled. Routing holds the command's `shared_ptr` across both `update()` and `trigger()`, so an updater may remove its own command. A handler returning `true` consumes the key. A repeat consumes the key but triggers only an auto-repeat command.
  - **Built-in keys first** (final review F3): Space, Enter, Tab, Shift+Tab, the arrows and Escape with no other modifier go to the built-in focus handling (activation and navigation in focus.cpp) before plain-key bindings are matched; a binding gets such a key only when the built-in handling does not use it. Space and Enter are used whenever an enabled widget has focus, Tab and Shift+Tab whenever the window has a focusable widget, an arrow when spatial navigation finds a widget to move to, Escape when it closes a popup. So an application `Space` command does not stop a focused Button from being pressed with Space, and still fires when nothing focused uses Space. Bindings with modifiers keep the order above. Documented in command.hpp.
  - **Text input wins:** while the focused widget accepts text input, a binding whose resolved modifiers include none of Ctrl, Alt or Super is not matched, except F1-F12. Ctrl+Alt without Super counts as none (AltGr), matching TextField's rule (text_field.cpp:489), so a Ctrl+Alt binding does not fire and type at once. On Apple (`appleModifiers()` on), Option (Alt), with or without Shift, and neither Cmd nor Ctrl also counts as none: Option types characters on macOS (final review F2, amending this Decision for Apple).
  - Menus (2a-2 Task 2) and modal dialogs (2a-2 Task 6) add their own suppression rules there; 2a-1 has neither.
  - Checkable commands toggle on `trigger()`. A command with a group checks itself and unchecks the others of that group; triggering a checked radio keeps it checked.
- **UndoStack semantics.**
  - `push` runs the command's `redo()` first ("do"); if that throws nothing is pushed. Then the redo tail is discarded, and the command merges into the top entry when both `mergeId()`s are equal and not -1, the top is not the clean state, and `top.mergeWith(next)` returns true.
  - `beginMacro(label)`/`endMacro()` nest; the outermost macro becomes one entry, undone in reverse. An empty macro adds nothing. Inside a macro, merging is with the macro's last child.
  - `changed` also fires on `beginMacro` and `endMacro`.
  - `setLimit(n)` (0, the default, is unlimited) drops the oldest entries; dropping the clean entry makes the clean state unreachable until `setClean()`.
  - `push`, `undo`, `redo`, `beginMacro` or `clear` called from inside a command's `undo()`/`redo()` throws `std::logic_error`; so do `undo`/`redo` inside an open macro, and `endMacro` without `beginMacro`.
  - A throwing `undo()`/`redo()` leaves the index unchanged. For a macro, the children already reverted are re-applied, then the exception propagates.
  - `bindUndoCommands(stack, undo, redo)` returns an RAII `UndoBinding`: the commands' enabled state follows `canUndo()`/`canRedo()`, their labels become `prefix + " " + undoLabel()` with `&` escaped as `&&` (just the prefix when empty) and likewise for Redo, where the prefix is the label the command had at bind time (default `"Undo"`/`"Redo"`), and triggering them calls the stack. The most recent binding of a command pair owns it (final review F1): a new binding for the same commands makes the earlier one inert (it stops reacting and never touches labels or enabled state, even when destroyed); the bind-time labels are captured once, by the first binding, and carried forward, so prefixes never stack; destroying the active binding restores the bind-time labels and disables both commands, and an older binding still alive does not reactivate. One trigger undoes exactly one stack, the active binding's. Undo is enabled only when `canUndo() && !inMacro()`, Redo likewise (`undo()` inside a macro throws). It holds a weak link to the stack, so a binding that outlives its stack does nothing, and a `ScopedConnection` on each command's `removed`, so a removed command is dropped from the binding. `undo.hpp` documents that lambda merging assumes lambdas that set state.
- **Editor density** (design §6 item 7, §2.7).
  - `ThemeTokens` gains `controlPadX` (12), `controlPadY` (6), `itemPadX` (8), `itemPadY` (5), `panelPad` (12), and `palette.success`, `palette.warning` (used by 2a-2 toasts) and `palette.scrim` (used by the 2a-2 dialog). File names: `control-pad-x`, `control-pad-y`, `item-pad-x`, `item-pad-y`, `panel-pad`, `success`, `warning`, `scrim`.
  - Built-in rules read them: Button padding `{controlPadX, controlPadY}`, Dropdown `{controlPadX, controlPadY, 32, controlPadY}` (32 stays: the arrow's room), TextField `{itemPadX, controlPadY}`, DropdownItem `{itemPadX, itemPadY}`, Tooltip `{itemPadX, 4}`, Panel `all(panelPad)`. Default values give exactly today's styles. **Visible change:** Panel padding no longer follows `spacingUnit` (it was `spacingUnit * 3`); `panelPad` replaces it, and `widgets.wbtheme` now writes `$panel-pad` instead of the literal 12. No built-in rule reads `spacingUnit` any more: `spacing-unit` is a host token (theming.md section 1 says so). The editor value 3 stays for hosts; the pad tokens deliver L2 §2.7's denser spacing.
  - `themes::editorDarkTokens()`/`editorLightTokens()`: the dark/light tokens with `fontSize` 12, `spacingUnit` 3, `radiusSm` 3, `radiusMd` 4, `radiusLg` 6, `controlPadX` 8, `controlPadY` 3, `itemPadX` 6, `itemPadY` 2, `panelPad` 6, `transitionSeconds` 0.08. `themes::editorDark()`/`editorLight()` are shared instances like `dark()`.
  - Palette: dark `success #3FB950`, `warning #D29922`, `scrim #00000080`; light `success #1A7F37`, `warning #9A6700`, `scrim #0000004D`. The editor presets share them.
  - `.wbtheme`: `@base` accepts `editor-dark` and `editor-light`; the theme switcher gains `editor_dark.wbtheme` and `editor_light.wbtheme` (tokens, then `@import "widgets.wbtheme"`), and the golden test compares them with the presets.
- **Target.** All of 2a-1 sits in `widgetbox::core`, because core input routing calls it: `Window::routeKeyboard` calls the command registry. This amends OD §6.1, which lists `widgetbox::editor` as its own target, for 2a-1 only. Whether 2a-2's widgets go in a `widgetbox::editor` target is decided at 2a-2's preflight.
- **Native popup windows:** decided in 2a-2 (Decisions, "Menus and dropdowns stay inside their window").
- **Out of scope, recorded** in the disposition table.

---

## File Structure

```
include/widgetbox/widget.hpp       insert, indexOf, npos, moveTo, windowChanged, measureCached,
                                   arrangeCached, layout cache fields, pendingRemoval_
include/widgetbox/context.hpp      Window::layoutEpoch; Context::textCache, commands,
                                   appleModifiers/setAppleModifiers
include/widgetbox/signal.hpp       amortised compaction
include/widgetbox/layout.hpp       Grid::setRows
include/widgetbox/widgets.hpp      Dropdown::windowChanged override
include/widgetbox/event.hpp        Key additions
include/widgetbox/text_cache.hpp   (new) TextCache
include/widgetbox/shortcut.hpp     (new) Shortcut
include/widgetbox/command.hpp      (new) Icon, ShortcutScope, KeyBinding, Command, CommandRegistry
include/widgetbox/undo.hpp         (new) UndoCommand, UndoStack, UndoBinding, bindUndoCommands
include/widgetbox/theme.hpp        density and palette tokens, themes::editor*
include/widgetbox/widgetbox.hpp    includes the new headers
src/core/widget.cpp, context.cpp, layout.cpp, focus.cpp, popup.cpp, dropdown.cpp,
  widgets.cpp, scroll_area.cpp, widget_text.cpp, text_field.cpp, themes_builtin.cpp, theme_parse.cpp
src/core/text_cache.cpp, shortcut.cpp, command.cpp, undo.cpp   (new)
src/sdl3/events.cpp                keyFromSdl
CMakeLists.txt                     WIDGETBOX_CORE_SOURCES
examples/theme_switcher/main.cpp, themes/{dark,light,widgets}.wbtheme,
  themes/editor_dark.wbtheme, themes/editor_light.wbtheme (new)
tests/core/test_tree.cpp, test_signal.cpp, test_dropdown.cpp, test_tooltip.cpp,
  test_relayout.cpp (new), test_layout.cpp,
  test_text_cache.cpp (new), test_shortcut.cpp (new), test_command.cpp (new), test_undo.cpp (new),
  test_theme.cpp, test_theme_parse.cpp, test_theme_file_examples.cpp
tests/sdl3/test_events.cpp, tests/text/test_shaping.cpp
docs/guides/theming.md, docs/superpowers/notes/2026-10-21-layer1a-followups.md
```

The core test glob picks up new test files. New core sources go into `WIDGETBOX_CORE_SOURCES`; new headers into `widgetbox.hpp`.

---

### Task 1: Tree API: insert, moveTo, windowChanged; cheaper removal checks and signals

**Files:**
- Modify: `include/widgetbox/widget.hpp`, `include/widgetbox/signal.hpp`, `include/widgetbox/context.hpp`, `src/core/widget.cpp`, `src/core/context.cpp` (deferRemove, flush, removalPending), `src/core/focus.cpp` (collectFocusable), `src/core/popup.cpp` (the Overlay's "anchor in another window" mark becomes a debug assert), `src/core/dropdown.cpp` (windowChanged), `include/widgetbox/widgets.hpp` (Dropdown's `windowChanged` override)
- Test: `tests/core/test_tree.cpp`, `tests/core/test_signal.cpp`, `tests/core/test_dropdown.cpp`

**Interfaces:**
- Produces (widget.hpp):
  - `static constexpr std::size_t npos = static_cast<std::size_t>(-1);`
  - `template<class T, class... A> T& insert(std::size_t index, A&&... args)`: like `add`, at `min(index, children().size())`. `add` becomes `insert(npos, ...)`. Private `attach(std::unique_ptr<Widget>, std::size_t index)`.
  - `std::size_t indexOf(const Widget& child) const`: the position, or `npos`.
  - `bool moveTo(Widget& newParent, std::size_t index = npos)`, as in Decisions: throws `std::logic_error` unless the widget and `newParent` are both in windows of the same Context (and for the cases in Decisions); a cross-window move first closes every open popup of the old window in the subtree or anchored in it with `Popup::close()` (so `closed` fires inside the move's DispatchGuard, before `blurred`); after the unavailable path (user code runs in `blurred`) it re-checks the refusal conditions and that `parent()` is unchanged and returns `false` if either failed; a nested `moveTo` of a widget already mid-move throws `std::logic_error`.
  - `protected: virtual void windowChanged(Window* /*old*/) {}`: called after a move that changed `window()`, top-down over the moved subtree, inside a dispatch scope.
  - Private `bool pendingRemoval_ = false;`.
- Produces (context.hpp): `Context::removalPending` keeps its signature; `deferRemove` sets the flag, `flushDeferred` clears it on survivors (a widget whose removal was cancelled by its ancestor's).
- Produces (signal.hpp): `Block` gains `std::size_t compactAt = 8`; `connect` compacts only when `slots.size() >= compactAt`, then sets `compactAt = std::max<std::size_t>(8, 2 * slots.size())`. `Signal` gets `friend struct TestAccess`, which exposes the raw slot count and a compaction counter.
- Dropdown: `windowChanged` moves its list popup (if any, already closed by `moveTo`) into the new window's overlay with `moveTo`.

- [ ] **Step 1: Write the failing tests** (`test_tree.cpp` unless noted):
  - "insert places a child at an index and clamps past the end": children `a, b`; `insert<Probe>(1)` gives `a, x, b`; `insert<Probe>(99)` appends.
  - "indexOf finds a child and returns npos otherwise".
  - "moveTo reorders within a parent": `a, b, c` in a Column, `c.moveTo(col, 0)` gives `c, a, b`; after `update(0)`, `c.bounds().y == col.bounds().y`.
  - "moveTo reparents and invalidates both parents' layout": after `update(0)`, the moved widget lies inside the new parent and the old parent's remaining child moved up.
  - "moveTo keeps focus and a pointer capture within the same window": press a Button, `moveTo` it into another Row of the same window from a posted job, release over its new bounds: `clicked` fires once, it still has focus.
  - "moveTo to another window clears focus, hover and captures and closes anchored popups": a focused, hovered Button with an open Popup anchored to it moves to window 2: the popup's `closed` fired once, before `blurred`; `blurred` fired once, window 1's `focusedWidget()` is null, the popup `isOpen()` is false right after `moveTo`, clean under ASan.
  - "moveTo refuses a cycle, a window root and the overlay": `CHECK_THROWS_AS(parent.moveTo(child), std::logic_error)`, likewise `w.root().moveTo(x)` and a target in another Context.
  - "moveTo into a detached tree throws": `CHECK_THROWS_AS` `std::logic_error` for a `newParent` that is in no window, and for a widget that is in no window.
  - "a blurred handler that removes the moving widget makes moveTo return false": a cross-window move whose `blurred` handler calls `remove()` on the mover returns `false` and the tree is unchanged.
  - "a nested moveTo of a widget that is mid-move throws logic_error": from `blurred`, call `moveTo` on the mover again.
  - "moveTo returns false for a widget awaiting deferred removal": inside a posted job, `a.remove(); CHECK_FALSE(a.moveTo(other));`.
  - "moving a widget from its own click handler is safe" (ASan).
  - "windowChanged runs top-down after a move to another window": a probe subtree records `(name, old window id)` in order.
  - "a widget moved under a scoped theme re-resolves on the next update": the light-scoped Panel gives `style().background == lightTokens().palette.surfaceRaised` for a moved Button.
  - "Tab skips a subtree awaiting deferred removal".
  - test_dropdown: "a Dropdown moved to another window opens its list there": `d.moveTo(w2.root())`, activate, `d`'s popup `window() == &w2` and `isOpen()`.
  - test_signal: "connect after many disconnects keeps only live slots": 10000 times `{ auto c = s.connect(f); c.disconnect(); }`, then one live connect: `s.size() == 1`, emit calls `f` once; through `TestAccess` the raw slot vector holds at most 9 entries and the compactions counted are at most `10000 / 8 + 1` (counted, not timed).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` fails: no `Widget::insert`.
- [ ] **Step 3: Implement** as specified. `moveTo` holds a DispatchGuard and sets a per-widget moving flag; for a cross-window move it first closes the open popups in or anchored in the subtree with `Popup::close()`, then calls the old window's `onSubtreeUnavailable(*this)`, then re-checks the refusal conditions and `parent()` (returning `false` if either failed), then `setWindow`, then moves `afterLayout_` entries, then runs `windowChanged`.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build --output-on-failure`, `ctest --test-dir build-clang`, then `build-text-asan/tests/widgetbox_core_tests -sf "*test_tree.cpp,*test_signal.cpp,*test_dropdown.cpp"` (not `ctest -R`: it skips tests whose names do not contain those words).
- [ ] **Step 5: Commit.** `feat(core): Widget::insert and moveTo with per-window rules; O(depth) removal checks; amortised signal connect`

---

### Task 2: Relayout limited to the changed subtree; Grid row weights

**Files:**
- Modify: `include/widgetbox/widget.hpp`, `include/widgetbox/context.hpp`, `include/widgetbox/layout.hpp`, `src/core/widget.cpp`, `src/core/layout.cpp`, `src/core/context.cpp` (layoutWindows, epochs), `src/core/widgets.cpp` (Button, Panel), `src/core/scroll_area.cpp`, `src/core/popup.cpp` (TooltipPopup wrap width in arrange)
- Create: `tests/core/test_relayout.cpp`
- Test: `tests/core/test_layout.cpp`, `tests/core/test_tooltip.cpp`

**Interfaces:**
- Consumes: Task 1 (`moveTo` invalidates both parents). Task 2 extends `moveTo`: a cross-window move also calls `invalidateLayoutTree()` on the moved widget.
- Produces (widget.hpp):
  - `Size measureCached(Size available)`: public, non-virtual. Two LRU entries `{Size available; Size result;}`, plus the epoch they were taken in.
  - `void arrangeCached(Rect r)`: public, non-virtual.
  - Private: `bool measureStale_ = true, arrangeStale_ = true; Rect arrangedRect_{}; std::uint64_t layoutEpoch_ = 0;` and the cache array. `invalidateLayout()` behaves as in Decisions. Private `void invalidateLayoutTree()` (scoped `setTheme`).
- Produces (context.hpp): `std::uint64_t Window::layoutEpoch() const`; private `void Window::bumpLayoutEpoch()` (also sets `layoutDirty_`, `hoverDirty_` and requests a redraw). Epoch values are drawn from one counter per Context (a private `Context` member), so no two windows ever share a value. Context stores the last seen `fontsGeneration()` and provider address.
- Produces (layout.hpp): `Grid& Grid::setRows(std::vector<float> stretch)`.
- Every `->measure(` / `.measure(` of a child and every child `->arrange(` in `src/core` goes through the cached forms, except `Popup::place` and the window roots (`layoutWindows` calls `root->arrange(contentRect())`). `RootWidget::arrange` places its children with `arrangeCached`, and `arrangeCanvasChild` uses `arrangeCached`, which covers Canvas and the Overlay's non-popup children. Step 4 greps for it.

- [ ] **Step 1: Write the failing tests** (`test_relayout.cpp`; a `Leaf : Widget` counts `measure` and `arrange` calls and measures a settable `Size`):
  - "a leaf change re-measures only its ancestors": a root **Row** holding 10 Columns of 100 Leaves each (side by side), in a window of 400x1200 (100 x 10 = 1000, plus 10 of growth, fits, so no Column distributes a deficit). After `update(0)`, reset the counters; `leaf[3][50].set({20, 10})` (same size; calls `invalidateLayout()`) and `update(0)`:
    - `leaf[3][50].measures` is 1 or 2;
    - every other leaf has `measures == 0` and `arranges == 0`.
  - "a leaf that grows re-arranges only the siblings after it": `leaf[3][50].set({20, 20})`: leaves `[3][0..49]` have `arranges == 0`, `[3][51..99]` have `arranges == 1`, other columns 0 (the window is tall enough that no Column shrinks its children).
  - "setDpiScale, setUserScale, setTheme and setFontProvider re-measure every widget": after each, every leaf has `measures >= 1`.
  - "a fonts generation change re-lays out on the next update": a `CountingFont : MonoTestFont` (in an anonymous namespace, like test_dropdown.cpp's) with a settable `fontsGeneration()`; bump it, `update(0)`: `ctx.needsRedraw()` and every Label re-measured.
  - "a scoped setTheme re-measures its subtree only".
  - "showing a widget under a hidden parent lays it out": hide parent, change child, show parent: the child's bounds follow the change.
  - "a scrolled ScrollArea's children are not re-arranged by an unrelated change": scroll by 40, invalidate a widget outside it, update: arranges inside are 0 and the first child's `bounds().y == area.y - 40`.
  - "a widget moved to a window with another dpiScale is re-measured": a Label measured in window 1 moves to window 2 (a different `dpiScale`); it is re-measured and its size matches window 2's scale (epochs are per-Context, so equal counts in two windows cannot hide the move).
  - "a container that calls arrange directly still lays out its children" (a custom widget in the test).
  - test_tooltip: "a tooltip wraps at the width it is arranged with after a cached measure".
  - test_layout: "Grid row weights share the leftover height": Grid 100 high, two rows of 10-high cells, spacing 0, `setRows({0, 1})`: row 1 cell `bounds().h == 90`, row 0 stays 10. "Grid rows without weights size to content" (today's behaviour, unchanged).
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `Widget::measureCached`.
- [ ] **Step 3: Implement** as specified. `layoutWindows` calls `root->arrange(contentRect())` and the overlay's `arrange` directly, as today (no `arrangeCached` on roots); `RootWidget::arrange` places its children with `arrangeCached`. Before the loop it compares the provider's address and `fontsGeneration()` with the stored ones and bumps every window's epoch on a change.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build --output-on-failure` (the whole suite, layout and scroll tests included), `ctest --test-dir build-clang`, `build-text-asan/tests/widgetbox_core_tests -sf "*test_relayout.cpp,*test_layout.cpp,*test_tooltip.cpp,*test_scroll*.cpp"` (or `ctest --test-dir build-text-asan -R widgetbox_core_all`). Then `grep -nE '(->|\.)(measure|arrange)\(' src/core/*.cpp` lists only the cached wrappers, the overrides' own `Widget::arrange`/`BoxLayout::` base calls, `Popup::place` and the roots; it also prints `widget_text.cpp`'s `ctx->fonts().measure(` (a FontProvider call, expected until Task 3).
- [ ] **Step 5: Commit.** `feat(core): measure and arrange caches with layout epochs; relayout only the invalidated path; Grid row weights`

---

### Task 3: Shaped-text cache

**Files:**
- Create: `include/widgetbox/text_cache.hpp`, `src/core/text_cache.cpp`, `tests/core/test_text_cache.cpp`
- Modify: `include/widgetbox/context.hpp`, `src/core/context.cpp` (owns the cache; `setFontProvider` clears it), `src/core/widget_text.cpp`, `src/core/text_field.cpp:670`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`, `include/widgetbox/text.hpp` (drop "a shaped-run cache" from the Deferred list)

**Interfaces:**
- Produces (text_cache.hpp):
  - `class TextCache { public: explicit TextCache(std::size_t capacity = 4096); ... };`
  - `std::shared_ptr<const GlyphRun> shape(FontProvider& f, std::string_view utf8, std::string_view family, float size, float scale, const TextOptions& o);`
  - `Size measure(FontProvider& f, std::string_view utf8, std::string_view family, float size, float scale, const TextOptions& o);`
  - `void setCapacity(std::size_t n)` (0 means 1), `std::size_t capacity() const`, `std::size_t size() const`, `void clear()`, `std::uint64_t hits() const`, `std::uint64_t misses() const`.
  - Key: kind (shape or measure), text, family, the bit patterns of `size`, `scale` and `maxWidth`, `wrap`, `elide`. Shape and measure entries share the LRU.
- Produces (context.hpp): `TextCache& Context::textCache()`.

- [ ] **Step 1: Write the failing tests** (`test_text_cache.cpp`; `CountingFont : MonoTestFont`, in an anonymous namespace (Tasks 2 and 3 each add one to the same binary), counts `shape` and `measure` and has settable `atlasGeneration()` and `fontsGeneration()`):
  - Counting: `CountingFont::measure` counts the call and returns `MonoTestFont::shape(...).size` (a qualified, non-virtual call, so it is not counted as a shape); otherwise one provider measure would add one shape and `shapes` would read 200 instead of 100.
  - "painting the same labels twice shapes each once": 100 Labels with distinct text, `update(0)`, `paintWindow` twice: `shapes == 100`.
  - "changing one label reshapes only that label": `setText` on one, update, paint: `shapes == 101`.
  - "an atlas generation change reshapes everything once": bump `atlasGeneration`, paint twice: `shapes == 200`.
  - "a fonts generation change clears measures and shapes".
  - "setFontProvider clears the cache": `ctx.textCache().size() == 0` right after.
  - "capacity evicts the least recently used entry": capacity 2; shape `a`, `b`, `a`, `c`, then `b`: `misses() == 4`, `hits() == 1`.
  - "a returned run stays valid after eviction": hold the `shared_ptr` from `a`, evict it, its `dst.size()` is unchanged.
  - "different options, sizes or scales are different entries".
  - "relayout measures text through the cache": Labels re-measured by an epoch bump with unchanged text cost no new provider `measure` calls when the provider and its generations are unchanged (`setUserScale` back and forth: second time `measures` unchanged).
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `widgetbox/text_cache.hpp`.
- [ ] **Step 3: Implement** with an `std::list` LRU and an `std::unordered_map<std::string, iterator>`.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build --output-on-failure`, `build-text-asan/tests/widgetbox_core_tests -sf "*test_text_cache.cpp"` (or `ctest --test-dir build-text-asan -R widgetbox_core_all`). `grep -rn 'fonts()\.\(shape\|measure\)(' src/core` prints nothing (with `-r`: without it grep reports a directory and the check proves nothing).
- [ ] **Step 5: Commit.** `feat(core): shaped-text cache keyed on provider generations`

---

### Task 4: Full key set and Shortcut

**Files:**
- Create: `include/widgetbox/shortcut.hpp`, `src/core/shortcut.cpp`, `tests/core/test_shortcut.cpp`
- Modify: `include/widgetbox/event.hpp`, `include/widgetbox/context.hpp`, `src/core/context.cpp`, `src/sdl3/events.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`
- Test: `tests/sdl3/test_events.cpp`, `tests/text/test_shaping.cpp`

**Interfaces:**
- Produces (event.hpp): the `Key` values in Decisions, appended after `Back`.
- Produces (shortcut.hpp):
  - `struct Shortcut { Key key = Key::Unknown; bool primary = false, ctrl = false, alt = false, shift = false, super = false; friend bool operator==(const Shortcut&, const Shortcut&) = default; };`
  - `static std::optional<Shortcut> Shortcut::parse(std::string_view text);`
  - `std::string Shortcut::text(bool apple) const;`
  - `bool Shortcut::matches(const KeyEvent& e, bool apple) const;` (key-down or up alike; the caller checks `down`).
  - `bool Shortcut::hasCommandModifier(bool apple) const;`: Ctrl, Alt or Super after resolving Primary (Task 5's text-input rule).
- Produces (context.hpp): `bool Context::appleModifiers() const`, `void Context::setAppleModifiers(bool)`.

- [ ] **Step 1: Write the failing tests:**
  - "Shortcut parse accepts modifiers in any order and case": `parse("shift+primary+s") == Shortcut{.key = wb::Key::S, .primary = true, .shift = true}`; `parse("Ctrl+F5")->key == wb::Key::F5`; `parse("Alt+[")->key == wb::Key::LeftBracket`.
  - "Shortcut parse rejects unknown names, empty keys and repeated modifiers": `""`, `"Ctrl+"`, `"Ctrl+Ctrl+S"`, `"Hyper+S"`, `"S+Ctrl"` are all `nullopt`.
  - "Shortcut text off Apple": `"Primary+Shift+S"` gives `"Ctrl+Shift+S"`; `"F5"` gives `"F5"`; `"Primary+Delete"` gives `"Ctrl+Del"`; `"Alt+PageDown"` gives `"Alt+PgDn"`.
  - "Shortcut text on Apple": `"Primary+Shift+S"` gives `"⇧⌘S"`; `"Ctrl+Alt+X"` gives `"⌃⌥X"`.
  - "Primary matches Ctrl off Apple and Cmd on Apple, exactly": `KeyEvent{Key::S, true, false, {.ctrl = true}}` matches with `apple = false` only; `{.super = true}` with `apple = true` only; adding `shift` fails both.
  - "appleModifiers defaults to the build platform and can be set".
  - sdl3: "sdl3: keyFromSdl maps letters, digits, function keys and punctuation": `SDLK_B` to `Key::B`, `SDLK_0` to `Num0`, `SDLK_F12` to `F12`, `SDLK_MINUS` to `Minus`, `SDLK_GRAVE` to `Grave`, `SDLK_INSERT` to `Insert`, `SDLK_APPLICATION` to `Menu`; the old mappings unchanged.
  - text: "text: the default face covers the Apple modifier symbols": `shapeLine` of each of U+2303, U+2325, U+21E7, U+2318 in the default family gives a glyph id other than 0 (see the fallback in Decisions if it fails).
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `widgetbox/shortcut.hpp`.
- [ ] **Step 3: Implement** as specified. One table of `{Key, parse names, display name}` drives parse and text.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build --output-on-failure` (every existing `switch` on `Key` still has its `default:`), `ctest --test-dir build -R "sdl3: keyFromSdl|text: the default face"`.
- [ ] **Step 5: Commit.** `feat(core): letter, digit, function and punctuation keys; Shortcut parse, display and match with Primary`

---

### Task 5: Commands, key bindings and scoped shortcut routing

**Files:**
- Create: `include/widgetbox/command.hpp`, `src/core/command.cpp`, `tests/core/test_command.cpp`
- Modify: `include/widgetbox/context.hpp`, `src/core/context.cpp` (owns the registry; it outlives the windows, see Step 3), `src/core/focus.cpp` (routeKeyboard), `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: `Shortcut`, `Context::appleModifiers()` (Task 4).
- Produces (command.hpp):
  - `struct Icon { TextureId texture{TextureId::Invalid}; Size size{16, 16}; Rect uv{0, 0, 1, 1}; bool monochrome = true; friend bool operator==(const Icon&, const Icon&) = default; };` (monochrome: drawn tinted with the widget's foreground).
  - `struct ShortcutScope { enum class Kind { Application, Window, Widget }; Kind kind = Kind::Application; Window* window = nullptr; Widget* widget = nullptr; static ShortcutScope application(); static ShortcutScope of(Window& w); static ShortcutScope of(Widget& w); };`. `bindKey` and `setScope` with `ShortcutScope::of(w)` throw `std::logic_error` when `w.window()` is null. When a scope widget or window dies, the command keeps `kind` but nulls the pointer, so `scope().widget`/`.window` read null.
  - `class KeyBinding`: move-only RAII holding a weak handle to the registry, like `Connection` (`disconnect` or destruction after the registry or Context is gone is a no-op); default-constructible (inactive); `void disconnect()`, `bool active() const` (false once disconnected or its scope died); `enum Priority { Normal, Fallback };`.
  - `class Command : public std::enable_shared_from_this<Command>`:
    - `const std::string& id() const`, `const std::string& label() const`, `Command& setLabel(std::string)`; label markup: `&` marks a mnemonic and `&&` is a literal `&`; `std::string plainLabel() const` strips the marks (tooltips use it)
    - `const std::optional<Shortcut>& shortcut() const`, `Command& setShortcut(std::optional<Shortcut>)`, `const ShortcutScope& scope() const`, `Command& setScope(ShortcutScope)`
    - `bool enabled() const`, `Command& setEnabled(bool)`; `bool checkable() const`, `Command& setCheckable(bool)`; `bool checked() const`, `Command& setChecked(bool)` (a group member unchecks the others); `const std::string& group() const`, `Command& setGroup(std::string)` (implies checkable)
    - `const std::optional<Icon>& icon() const`, `Command& setIcon(std::optional<Icon>)`; `Command& setAutoRepeat(bool)`, `bool autoRepeat() const`
    - `Command& setUpdater(std::function<void(Command&)>)`, `void update()` (runs it; menus and toolbars call it before showing)
    - `bool trigger()`: false when disabled; else toggles or checks as in Decisions, emits `triggered`, returns true.
    - `Signal<> triggered, changed, removed;` (`changed` after any setter that changed a value, once per call); `Command& onTriggered(std::function<void()>)`.
  - `class CommandRegistry`:
    - `Command& add(std::string id, std::string label, std::optional<Shortcut> shortcut = std::nullopt)`: throws `std::logic_error` on a duplicate id.
    - `Command* find(std::string_view id) const`, `bool remove(std::string_view id)` (emits `removed`; the object lives while a `trigger()` on it runs), `std::vector<Command*> commands() const` (add order).
    - `[[nodiscard]] KeyBinding bindKey(Shortcut s, ShortcutScope scope, std::function<bool()> handler, KeyBinding::Priority p = KeyBinding::Normal)`: `Fallback` bindings are tried after every normal binding at every level.
    - `std::vector<Command*> commandsFor(const Shortcut& s) const` (for tools and conflict reports).
- Produces (context.hpp): `CommandRegistry& Context::commands()`. Routing in `Window::routeKeyboard`, for every unconsumed key-down whether or not a widget has focus (after `dispatch(focused_, e)` when something is focused) and before Tab and arrow navigation: private `bool Window::routeShortcut(const KeyEvent& k)`. It holds the command's `shared_ptr` across both `update()` and `trigger()`. In text-input mode, Ctrl+Alt without Super counts as no command modifier (AltGr).

- [ ] **Step 1: Write the failing tests** (`test_command.cpp`; `setAppleModifiers(false)` unless noted):
  - "an application shortcut triggers its command from any window", including with nothing focused.
  - "Primary+S triggers on Ctrl off Apple and on Cmd on Apple".
  - "the focused widget handles a key before any shortcut": a focused TextField with text and an application `Primary+A` command: the field selects all, `triggered` count 0.
  - "a plain-key shortcut does not fire while a text field is focused": commands on `F`, `Shift+F` and `Insert` (a key TextField declines, so the test checks the rule itself, not TextField's handling of Delete) are not triggered while a TextField is focused; with a Button focused, `F` triggers; a Ctrl+Alt binding (no Super) is not triggered in a text field (AltGr). "F2 still fires while a text field is focused".
  - "a widget-scoped shortcut fires only with focus inside that widget, innermost first": panels A and B each scope a `Delete` command; an inner panel inside B scopes another: focus in the inner panel triggers the inner one only, focus in A triggers A's, focus elsewhere triggers none.
  - "a window-scoped shortcut beats an application one and fires only in its window".
  - "a disabled command's shortcut falls through to the next binding".
  - "the updater runs before a shortcut is matched": an updater that disables the command: not triggered, updater ran once.
  - "a repeat triggers only an auto-repeat command and is consumed either way": the repeat does not reach the focused Button's spatial navigation.
  - "checkable commands toggle on trigger and emit changed once".
  - "radio group commands check exactly one".
  - "removing a command from its own triggered handler is safe" (ASan).
  - "a binding scoped to a destroyed widget never fires": the scope Panel is removed, the key no longer triggers, `KeyBinding::active()` is false, `command.scope().widget == nullptr` (kind kept), clean under ASan.
  - "a KeyBinding unregisters when destroyed".
  - "a KeyBinding destroyed after its Context is safe" (ASan); a default-constructed `KeyBinding` is inactive.
  - "bindKey and setScope throw logic_error for a widget outside a window".
  - "a fallback binding is tried after every normal binding at every level": a window-scoped `Fallback` loses to an application-scoped normal binding on the same key; with no normal binding it fires.
  - "an updater that removes its own command is safe" (ASan): routing holds the `shared_ptr` across `update()` and `trigger()`.
  - "plainLabel strips mnemonic marks": `"&File"` gives `"File"`, `"Fish && Chips"` gives `"Fish & Chips"`; `autoRepeat()` reads back what `setAutoRepeat` set.
  - "add throws on a duplicate id".
  - "a shortcut scoped to a panel fires while a popup anchored in it is focused": focus a DropdownItem of an open Dropdown inside the panel.
  - "a handler returning false lets the key continue": a binding on `Right` returning false; Right still moves focus spatially.
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `widgetbox/command.hpp`.
- [ ] **Step 3: Implement** as specified (`routeShortcut` runs for every unconsumed key-down, before Tab and arrow navigation). The registry is declared before `windows_` in Context, so it outlives every widget teardown; widget-scope bindings hold a `ScopedConnection` on the scope widget's `destroyed`, window-scope bindings on its root's `destroyed`.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build --output-on-failure`, `ctest --test-dir build-clang -R command`, `build-text-asan/tests/widgetbox_core_tests -sf "*test_command.cpp"` (the ASan tests are named for what they check, not "command").
- [ ] **Step 5: Commit.** `feat(core): command registry, key bindings, scoped shortcut routing after the focused widget`

---

### Task 6: UndoStack and Undo/Redo command binding

**Files:**
- Create: `include/widgetbox/undo.hpp`, `src/core/undo.cpp`, `tests/core/test_undo.cpp`
- Modify: `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: `Command` (Task 5).
- Produces (undo.hpp):
  - `class UndoCommand { public: virtual ~UndoCommand() = default; virtual void redo() = 0; virtual void undo() = 0; virtual std::string label() const { return {}; } virtual int mergeId() const { return -1; } virtual bool mergeWith(const UndoCommand& /*next*/) { return false; } };`
  - `class UndoStack`:
    - `void push(std::unique_ptr<UndoCommand> c)`; `void push(std::string label, std::function<void()> redo, std::function<void()> undo, int mergeId = -1)` (a lambda command; equal mergeIds merge by keeping the first `undo` and the latest `redo`: correct only for lambdas that set state, which `undo.hpp` documents).
    - `bool canUndo() const`, `bool canRedo() const`, `void undo()`, `void redo()`, `std::string undoLabel() const`, `std::string redoLabel() const`.
    - `std::size_t index() const`, `std::size_t count() const`, `void setLimit(std::size_t)`, `std::size_t limit() const`, `void clear()`.
    - `void setClean()`, `bool isClean() const`; `void beginMacro(std::string label)`, `void endMacro()`, `bool inMacro() const`.
    - `Signal<> changed;` (after every push, merge, undo, redo, clear, limit drop, `beginMacro` and `endMacro`), `Signal<bool> cleanChanged;`.
  - `class UndoBinding` (move-only RAII, disconnects everything; holds a `ScopedConnection` on each command's `removed` and drops that command when it fires) and `UndoBinding bindUndoCommands(UndoStack& s, Command& undo, Command& redo)`: Undo/Redo are enabled only when `canUndo()`/`canRedo()` and `!inMacro()`; labels are `prefix + " " + undoLabel()` with `&` escaped as `&&`, the prefix being the command's label at bind time (default `"Undo"`/`"Redo"`).

- [ ] **Step 1: Write the failing tests** (`test_undo.cpp`; an `int value` edited by lambda commands):
  - "push does and undo undoes": push `+5`: `value == 5`, `undo()`: 0, `redo()`: 5.
  - "push discards the redo tail": push, push, undo, push: `count() == 2`, `canRedo()` false.
  - "consecutive mergeable commands merge into one entry": three pushes with mergeId 7, whose lambdas set absolute values (`value = n` / `value = old`): `count() == 1`, one `undo()` restores 0.
  - "no merge across the clean point": push (7), `setClean()`, push (7): `count() == 2`, undo once: `isClean()`.
  - "limit drops the oldest and makes an unreachable clean state": `setClean()` at 0 pushes, limit 2, three pushes: `count() == 2`; undoing everything never gives `isClean()`.
  - "a macro is one entry and undoes in reverse": a log records `undo b`, `undo a`.
  - "nested macros make one entry" and "an empty macro adds nothing".
  - "push from inside undo throws logic_error", "undo inside an open macro throws logic_error", "endMacro without beginMacro throws logic_error".
  - "a throwing redo during push pushes nothing": `count() == 0`, the exception propagates.
  - "a throwing undo leaves the index unchanged", and "a throwing child undo re-applies the macro's reverted children".
  - "changed and cleanChanged fire": `cleanChanged(false)` on the first push after `setClean()`, `(true)` on the undo back.
  - "bound commands follow canUndo, canRedo and labels": after pushing `"Move"`: undo command enabled, label `"Undo Move"`; redo disabled with label `"Redo"`; triggering the undo command undoes.
  - "Undo is disabled while a macro is open": inside `beginMacro`, the undo and redo commands are disabled; `endMacro` re-enables them (`changed` fired on both).
  - "a binding whose command is removed does nothing" (ASan): remove a bound command from the registry, then push on the stack.
  - "an ampersand in an undo label is escaped": `undoLabel() == "Fish & Chips"` gives command label `"Undo Fish && Chips"` and `plainLabel() == "Undo Fish & Chips"`.
  - "a binding that outlives its stack does nothing" (ASan): destroy the stack, trigger the commands.
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `widgetbox/undo.hpp`.
- [ ] **Step 3: Implement** as specified. Re-entrancy is a member depth counter; the weak link is a `std::shared_ptr<bool>` the stack owns.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build --output-on-failure` (the whole suite), `build-text-asan/tests/widgetbox_core_tests -sf "*test_undo.cpp"` (ASan tests such as "a binding that outlives its stack does nothing" do not match `-R undo`).
- [ ] **Step 5: Commit.** `feat(core): UndoStack with merge, macros, limit and clean state; Undo/Redo command binding`

---

### Task 7: Editor density preset and the new tokens

**Files:**
- Modify: `include/widgetbox/theme.hpp`, `src/core/themes_builtin.cpp`, `src/core/theme_parse.cpp` (`kKnownNumbers`, `kKnownColors`, `@base`), `examples/theme_switcher/themes/dark.wbtheme`, `light.wbtheme`, `widgets.wbtheme`, `examples/theme_switcher/main.cpp` (a Density toggle: Default / Editor), `docs/superpowers/notes/2026-10-21-layer1a-followups.md` (the 2a-1 disposition table)
- Create: `examples/theme_switcher/themes/editor_dark.wbtheme`, `editor_light.wbtheme`
- Test: `tests/core/test_theme.cpp`, `tests/core/test_theme_parse.cpp`, `tests/core/test_theme_file_examples.cpp`, `docs/guides/theming.md`

**Interfaces:**
- Produces (theme.hpp): `ThemeTokens::palette` gains `Color success, warning, scrim;` (after `danger`; `scrim` is dark `#00000080`, light `#0000004D`, shared by the editor presets, file name `scrim`); `ThemeTokens` gains `float controlPadX = 12, controlPadY = 6, itemPadX = 8, itemPadY = 5, panelPad = 12;`. `themes::editorDarkTokens()`, `editorLightTokens()`, `editorDark()`, `editorLight()` with the values in Decisions.
- Built-in rule changes (exact, in `addRules` order): Panel `.padding = Insets::all(k.panelPad)`; Button `.padding = Insets{k.controlPadX, k.controlPadY, k.controlPadX, k.controlPadY}`; TextField `Insets{k.itemPadX, k.controlPadY, k.itemPadX, k.controlPadY}`; Dropdown `Insets{k.controlPadX, k.controlPadY, 32, k.controlPadY}`; DropdownItem `Insets{k.itemPadX, k.itemPadY, k.itemPadX, k.itemPadY}`; Tooltip `Insets{k.itemPadX, 4, k.itemPadX, 4}`. No new triples.
- **Theme files (same task):** `widgets.wbtheme` writes the same rules with `$panel-pad`, `$control-pad-x`, `$control-pad-y`, `$item-pad-x`, `$item-pad-y` (for example `Button { ... padding: $control-pad-y $control-pad-x; ... }`), and drops the "literal 12" comment. `dark.wbtheme` and `light.wbtheme` add the eight new tokens with the default values and palette. `editor_dark.wbtheme`/`editor_light.wbtheme` set the editor tokens (and the same custom `hover-*`/`press-*` tokens as their base) and import `widgets.wbtheme`.
- Golden test: `tokenDifference` compares the eight new tokens; "the example theme files reproduce the built-in themes" gains the cases `editor_dark.wbtheme` with `editorDarkTokens()` and `editor_light.wbtheme` with `editorLightTokens()`; "widgets.wbtheme follows every token like the built-in rules" sets every new token (`scrim` included, so a built-in rule can read `palette.scrim`) to a distinct value (and may now change `spacing-unit`, whose comment it drops).

- [ ] **Step 1: Write the failing tests:**
  - test_theme: "the default tokens reproduce the Layer 1 paddings": `resolve("Button", "", 0).padding == Insets{12, 6, 12, 6}`, Panel `Insets::all(12)`, TextField `{8, 6, 8, 6}`, DropdownItem `{8, 5, 8, 5}`, Tooltip `{8, 4, 8, 4}`.
  - test_theme: "the editor density preset is denser": with `editorDark()` as the Context theme, a Button "OK" measures height `12 * 1.2 + 6 = 20.4` (MonoTestFont) against `14 * 1.2 + 12 = 28.8` with `dark()`; Panel padding is 6.
  - test_theme: "editorDark and editorLight are shared instances".
  - test_theme_parse: "@base editor-dark starts from the editor tokens": `auto r = wb::parseTheme("@base editor-dark;"); REQUIRE(r.ok()); CHECK(r.theme->tokens().fontSize == 12);` (`parseTheme` returns `ThemeParseResult` by value) and Button padding `{8, 3, 8, 3}`; "the density tokens are known names": `@tokens { control-pad-x: 9; success: #00FF00; scrim: #00000080; }` sets `controlPadX == 9`, `palette.success` and `palette.scrim`.
  - test_theme_file_examples: the two new file cases and the extended distinct-token case.
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `ThemeTokens::controlPadX`.
- [ ] **Step 3: Implement** as specified, and update `docs/guides/theming.md` section 1 (the token table: the eight new tokens; `editor-dark`/`editor-light` under `@base`; the presets) and section 6 (`@base` values; Panel padding now `$panel-pad`). Section 1 also records that `spacing-unit` is a host token no built-in rule reads any more (the editor value 3 stays for hosts). Then write the disposition table below into `docs/superpowers/notes/2026-10-21-layer1a-followups.md`, so 2a-1 is complete on its own; 2a-2 Task 8 adds only 2a-2's rows.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "theme|example_theme_switcher" --output-on-failure` (the smoke test fails on any `.wbtheme` diagnostic), then the whole suite.
- [ ] **Step 5: Commit.** `feat(theme): density and palette tokens, editor density presets, @base editor-dark and editor-light`

---

## Follow-up disposition (2a-1 and 2a-2)

Every "Layer 2" item in `docs/superpowers/notes/2026-10-21-layer1a-followups.md`, and the Layer 2 deferrals of the 1e-1 plan. 2a-1 Task 7 writes the 2a-1 rows into the notes file; 2a-2 Task 8 adds only the 2a-2 rows.

| Item (source) | Where |
|---|---|
| Reparent / insert-at-index; `attach` private (notes "Layer 2") | 2a-1 Task 1 (`insert`, `moveTo`) |
| `updateStyleTree` O(N·depth) (notes "Layer 2" performance) | Already done in the 1e-1 final wave (the inherited theme is passed down); no task |
| Any invalidation re-lays out the whole window (notes "Layer 2" performance) | 2a-1 Task 2 (measure/arrange caches, epochs) |
| `collectFocusable` calls `removalPending` per node (notes "Layer 2" performance) | 2a-1 Task 1 (`pendingRemoval_` flag) |
| Signal compaction and `connect` are O(n) (notes "Layer 2" performance) | 2a-1 Task 1 (amortised compaction) |
| A shaped-run cache; every paint reshapes (deferred from 1b) | 2a-1 Task 3 (`TextCache`) |
| Grid row weights (1e-2 final review, "Layer 2") | 2a-1 Task 2 (`Grid::setRows`) |
| `FontSystem::addFont` does not request a relayout (1e-2 final review, small) | 2a-1 Task 2 (fonts generation bumps the layout epoch) |
| Arrow-key selection inside a Radio group (1e-1 final review, "Layer 2") | 2a-2 Task 4 (arrows move and check; Tab enters at the checked radio) |
| Keyboard scrolling of a ScrollArea with no focusable descendant (1e-1 final review, "Layer 2") | 2b: it needs the focusable-viewport or scroll-target model that the virtualized views define |
| Native popup windows (1e-1 Decisions, "Layer 2") | 2a-2 Decisions: no in 2a; revisit in 2c with the platform capabilities |
| Editable ComboBox (spec §7, 1e-1 finding 18) | 2d (as the design stages it) |
| Password fields, indeterminate ProgressBar, vertical Slider (1e-1 out of scope, "Layer 2") | 2d: form and editing widgets |
| Double-click timing from the platform (1e-1 out of scope, "Layer 2") | 2b: tree and table rows are its first real users |
| Multi-line editing (1e-1 out of scope, "Layer 2") | 2e (`TextEdit`) |
| Full Unicode bidi UAX #9 and line breaking UAX #14 (deferred from 1b, "Layers 2-3") | 2e: TextEdit wrapping and caret movement need them |
| Full UAX #29 graphemes (1e-1 Decisions, with UAX #14) | 2e |
| Colour emoji; SDF/MSDF glyphs (deferred from 1b, "Layers 2-3") | Layer 3 (game kit); unchanged |
| Windows root confinement compares case-sensitively, ignores trailing dots and 8.3 names (1e-2 final re-review, "Layer 2") | 2d: the `FileSystem` adapter and file dialogs own path handling on Windows |
| Release note: ScrollArea translates children instead of re-arranging (1e-1 final re-review) | 2a-1 Task 2 relies on it (stored arrange rects shift too); stays a release note |

---

## Revision log

Preflight rulings (`.superpowers/sdd/2026-10-24-layer2a-foundations/preflight.md`) applied to this plan. C2, C5 and C6 concern only 2a-2.

- P1: `moveTo` throws unless both widgets are in windows of one Context; test "moveTo into a detached tree throws" (Decisions, Task 1).
- P2: a cross-window `moveTo` closes popups in or anchored in the subtree first; the overlay mark becomes a debug assert (Decisions, Task 1).
- P3: `moveTo` re-checks refusals and `parent()` after `blurred` and returns `false`; nested mid-move throws; tests added (Decisions, Task 1).
- P4: unused names commented out in `windowChanged` and `mergeWith`; Global Constraints line (Tasks 1, 6).
- P5: `include/widgetbox/widgets.hpp` added to Task 1 Files.
- P6: `Signal` `friend struct TestAccess`; the signal test counts raw slots (at most 9) and compactions (at most 10000 / 8 + 1) (Task 1).
- P7: ASan runs use source-file filters; Task 6 also runs the whole suite on `build` (Global Constraints, Tasks 1, 2, 3, 5, 6).
- P8: relayout tests use a root Row of 10 Columns in a 400x1200 window (Task 2).
- P9: `layoutWindows` calls `root->arrange` directly; `RootWidget::arrange` uses `arrangeCached` (Decisions, Task 2).
- P10: one layout epoch counter per Context; cross-window `moveTo` calls `invalidateLayoutTree()`; test "a widget moved to a window with another dpiScale is re-measured" (Decisions, Task 2).
- P11: `arrangeCanvasChild` uses `arrangeCached`; the arrange exception is only `Popup::place` and the roots; Step 4 grep note (Decisions, Task 2).
- P12: `CountingFont::measure` returns `MonoTestFont::shape(...).size`; `CountingFont` in anonymous namespaces (Tasks 2, 3).
- P13: Task 3 grep uses `-rn`.
- P14: `KeyBinding` weak handle, default constructor, `[[nodiscard]] bindKey`; test "a KeyBinding destroyed after its Context is safe" (Decisions, Task 5).
- P15: dead scope nulls `scope().widget`/`.window`; asserted in the destroyed-widget test (Decisions, Task 5).
- P16: `bindKey`/`setScope` throw for a widget with no window; test added (Decisions, Task 5).
- P17: `routeShortcut` runs for every unconsumed key-down, focus or not (Decisions, Task 5).
- P18: the plain-key test uses `Insert` and `Shift+F` instead of Delete (Review Focus 1, Task 5).
- P19: Ctrl+Alt without Super counts as no command modifier in text-input mode; case added (Decisions, Task 5).
- P20: routing holds the command's `shared_ptr` across `update()` and `trigger()`; `autoRepeat()` added; test added (Decisions, Task 5).
- P21: merge test lambdas set absolute values; `undo.hpp` documents the assumption (Decisions, Task 6).
- P22: `changed` fires on `beginMacro`/`endMacro`; Undo/Redo disabled in a macro; test added (Decisions, Task 6).
- P23: `UndoBinding` holds a `ScopedConnection` on each command's `removed`; test added (Decisions, Task 6).
- P24: `parseTheme` test uses `auto r` and `r.ok()` (Task 7).
- P25: theming.md records `spacing-unit` as a host token the built-in rules no longer read (Decisions, Task 7).
- P26: File Structure lists the files Tasks 1-2 change; Task 7 writes the 2a-1 disposition table (File Structure, Task 7, disposition heading).
- P27: Decisions "Target" entry: 2a-1 is in `widgetbox::core`, amending OD §6.1 for foundations only; 2a-2's target is decided at its preflight (Decisions, Global Constraints).
- C1: `KeyBinding::Fallback` priority tried after every normal binding at every level; test added (Decisions, Task 5).
- C3: label markup (`&`, `&&`) and `Command::plainLabel()` defined here; the Undo/Redo label prefix is the bind-time label with `&` escaped; test added (Decisions, Tasks 5, 6).
- C4: `palette.scrim` (file name `scrim`) added to `ThemeTokens`, presets and theme files; eight new tokens (Architecture, Decisions, Task 7).

Final review fixes (`.superpowers/sdd/2026-10-24-layer2a-foundations/final-review.md`, controller rulings):

- F1: the newest `UndoBinding` owns its Undo/Redo commands; older bindings go inert; bind-time labels are captured once per pair and carried forward; destroying the active binding restores them and disables both commands; tests added (Decisions, Task 6).
- F2: with `appleModifiers()` on, Option (with or without Shift) and no Cmd or Ctrl counts as no command modifier in text-input mode, amending the AltGr Decision for Apple; test added (Decisions, Task 5).
- F3: unmodified Space, Enter, Tab, Shift+Tab, arrows and Escape go to built-in focus handling before plain-key bindings; modified bindings keep their order; documented in command.hpp; test added (Decisions, Task 5).
