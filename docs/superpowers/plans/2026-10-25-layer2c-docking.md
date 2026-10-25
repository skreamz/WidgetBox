# WidgetBox Layer 2c-1: Docking in a Window (tabs, splits, drop targets, floating frames, layouts) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Unity-like docking inside one window: panels with tabs, docked into splits, re-ordered and re-docked by dragging a tab onto clear drop targets with a live preview, floated into resizable in-window frames and docked back, maximised, closed and re-opened, and saved to and restored from human-readable text that survives unknown panel ids. The 2c items of the follow-up notes come first: the capturing widget owns the cursor, Splitter keyboard resizing and re-show sizes, a Toolbar overflow menu, press-drag-release menus and two `moveTo` residuals. Tear-off into OS windows, re-docking across them and the platform capabilities follow in **2c-2** (`2026-10-25-layer2c2-os-windows.md`), which builds on everything here.

**Architecture:**
- **Model first.** A plain-data `DockLayout` (a tree of split and tab-stack nodes plus floating areas, closed panels and per-panel state) with pure operations (dock at a side, tab at an index, float, remove, normalise) and a line-based text format. It has no widgets and is tested on its own.
- **Widgets from the model.** `DockSpace` (the main `DockArea`) owns the panels and the model; after each change it reconciles its widget tree: `DockStack`s (a `TabView` of `DockPanel`s) and `Splitter`s tagged `dock`, reusing the widgets of untouched nodes and moving panels with `moveTo`, so content, focus and state survive.
- **Building blocks.** `TabBar` and `TabView` are general widgets; docking uses them, hosts can too.
- **Dragging.** A tab dragged out of its bar starts a 2b-2 drag session carrying `kDockPanelFormat`; every `DockArea` is a drop target that answers zones (Unity) and markers (explicit targets), with a preview rectangle in a `DockDropOverlay`. A release over no target floats the panel in a `DockFrame` in the window's overlay.

**Tech Stack:** C++26 mode (common subset), CMake 4.4, Ninja, doctest 2.4.12, SDL 3.4.18. Compilers: GCC 16.2, Clang 23, NDK r30.

**Spec:** `docs/superpowers/specs/2026-10-24-layer2-editor-kit-design.md` (§2 goal 1 "Unity-like docking", goal 6 "splitter", "drag and drop … a panel tab onto a dock target"; §4 docking anti-goals; §6 "2c", "Layout persistence", "Platform capabilities"; §8; §9 "visual details of the dock drop targets", "layout file format"), under `docs/superpowers/specs/2026-10-21-widgetbox-design.md` (§6.3 multiple OS windows and `setDetachable`, §6.4 lifetime, §6.5 layout, §6.7 theming). Scope inputs: every item marked 2c in `docs/superpowers/notes/2026-10-21-layer1a-followups.md` (disposition table at the end). **Depends on** 2a-1, 2a-2, 2b-1 and 2b-2, merged on `main` (c4bb51f); their Decisions and Global Constraints apply unchanged. Interfaces below are written against the merged headers (`widget.hpp`, `context.hpp`, `backend.hpp`, `drag_drop.hpp`, `splitter.hpp`, `toolbar.hpp`, `menu.hpp`, `popup.hpp`, `dialog.hpp`, `widgets.hpp`, `layout.hpp`).

## Global Constraints

- Everything in 2b-2's Global Constraints, verbatim: the C++26 subset and the iOS 15 bans (no `std::filesystem`, `std::format`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `expected`), MIT and no new dependency, no OS calls in core (only `src/sdl3/` touches SDL), ASCII public headers (`\u` escapes in `.cpp`), `-Werror`, single-threaded UI with safe removal from any handler, doctest with no `;` in test names (ctest splits names on it and configure rejects them), layout units, counted (not timed) performance tests.
- **No enumerator named `None`** (X11 macro; `tests/core/test_hostile_macros.cpp`): this plan uses `DockSide::Center`, `DockNode::Kind::Tabs`.
- **Android:** only through `cmake -DJOB=android -P tools/ci/run.cmake` or `tools/mobile/android_smoke.sh` (port 5580). Never a bare `adb`; never emulator-5554, emulator-5556 or device 3B15AB00E3K00000. Never push.
- **Theme rules:** each task that adds built-in rules adds them in the same task to `src/core/themes_builtin.cpp` (`addRules`), `examples/theme_switcher/themes/widgets.wbtheme` (same order, tokens as `$name`) and `kBuiltinTriples` in `tests/core/test_theme_file_examples.cpp`. `highlight`, `selected`, `inactive` and `pressMix` are 2b-1's. Tab looks are resolved per tab state like `TableHeader` sections (no widget per tab, no per-tab transition).
- **Layout rule:** new containers use `measureCached`/`arrangeCached`; `measure` and `arrange` run no user code. The dock reconcile (`DockSpace` rebuilding stacks and splitters, `moveTo` of panels) runs only from public calls, handlers and `afterLayout()`, never from `measure`/`arrange`. Signals are emitted from handlers or `afterLayout()`.
- **Fluent helpers:** every public `Signal` a new widget declares has an `onName` helper returning that class; subclasses re-declare inherited helpers and setters returning their own type (`setTooltip` everywhere; `DockStack` re-declares `TabView`'s).
- **Target:** all of 2c-1 lives in `widgetbox::core` (Decisions, "Packaging").
- **Builds:** `build` (GCC, SDL3 off), `build-clang` (Clang, SDL3, examples), `build-text-asan`, `build-asan-sdl3`. Every verification step first runs `cmake --build <dir>` and confirms it exited 0: a failed reconfigure or build leaves stale binaries that still pass. ctest's `-R` matches test-case names (doctest_discover_tests), not files, so each task runs its own files with `build/tests/widgetbox_core_tests -sf="*test_a.cpp"` and then the whole suite. ASan runs use `build-text-asan/tests/widgetbox_core_tests -sf="*test_a.cpp"` (the `=` form; the space form silently filters nothing) or `ctest --test-dir build-text-asan -R widgetbox_core_all`. SDL tests are filtered with `-R sdl3`; their case names do not carry the `sdl3: ` prefix ctest adds.
- **Numbers in text:** the layout parser converts decimals with the theme parser's `decimalToFloat` (moved, unchanged, to `src/core/number_detail.hpp`); the writer formats weights and rects with integer arithmetic only.

## Review Focus

1. **Panels, stacks or the DockSpace going away mid-gesture** (a panel removed during its own tab drag, a `closed` handler removing the panel, the DockSpace removed from `layoutChanged`, a frame's last panel closed while the frame is being moved). Nothing dangles, the drag ends with `finished` once (or not at all for a dead source), the overlay and preview go, the cursor is restored. Tests: Task 6, "removing the DockSpace from a layoutChanged handler is safe"; Task 7, "removing the dragged panel during a dock drag cancels it safely"; Task 8, "removing a frame's panel from its closed handler is safe" and "closing the last panel of a frame while moving it is safe".
2. **Focus through docking.** A panel holding focus that is tabbed, split, floated, maximised, restored or re-docked keeps focus on the same widget, `focusWithinChanged` and `hoverWithinChanged` chains are right, and the active panel follows. Tests: Task 1, "a same-window moveTo that keeps the hover inside updates hoverWithinChanged"; Task 6, "a focused widget inside a re-docked panel keeps focus and the panel stays active"; Task 8, "floating and docking back keep focus"; Task 9, "restore keeps focus on a still-shown panel's focused widget".
3. **Hostile or stale layout text** (unknown or duplicate ids, missing panels, NaN, zero or negative weights, rects off the window, nesting past the depth limit, a newer version, garbage). Never a crash; unknown ids become placeholders; errors carry line numbers; a refused restore leaves the current layout as it was. Tests: Task 5, "parse reports errors with line numbers and returns nullopt", "nesting deeper than 64 levels is refused", "normalize repairs weights and current and drops duplicate ids"; Task 9, "a malformed layout is refused with line numbers and leaves the current layout".
4. **Small windows and many panels** (a window narrower than the stacks' minimums, 30 tabs in one stack, a frame larger than the window or a window shrunk under a frame). Nothing goes negative, every tab stays reachable through the overflow menu, every frame keeps 32 units of its tab strip on screen. Tests: Task 4, "too many tabs shrink to the minimum width, then the strip scrolls and the overflow menu lists every tab"; Task 6, "a window narrower than the stacks' minimums gives each its minimum scaled down"; Task 8, "the window shrinking keeps frames reachable".
5. **Touch.** A long press on a tab starts a dock drag, a quick swipe scrolls the strip, a tap selects, markers grow to 44 units, frame edges take 12 units. Tests: Task 4, "a touch long press on a tab starts a drag and a quick swipe scrolls the strip"; Task 7, "a touch long press on a tab docks it and the markers are touch-sized"; Task 8, "a touch drag on a frame edge resizes it".

---

## Decisions

- **Staging.** Design §6 lists 2c as one stage (dock spaces, tab stacks, splits and drop targets; tear-off into OS windows and re-docking; layouts as text). Like 2a and 2b it is split. 2c-1 (10 tasks) is docking inside a window, complete and usable on its own (desktop, embedded hosts without extra windows, phones). 2c-2 (7 tasks) adds the platform capabilities, OS-window tear-off with a cursor-following preview, re-docking across windows, the Wayland mode and multi-display restore.
- **Packaging (ruling for the reserved `widgetbox::editor`).** Docking lives in `widgetbox::core`, as all of 2a and 2b did: the dock drag runs through core's drag session and input routing, uses core's uninstalled helpers (`detail::measureText`, `layout_detail.hpp`, `overlay.hpp`) and needs a new core hook (`Widget::childDetached`). A separate static library would only add a link line; unused widgets cost nothing in a static link. `widgetbox::editor` stays reserved, now only for 2d's widgets, and is decided at the 2d preflight (default: core).
- **Model first.** `DockLayout` is plain data (`dock_layout.hpp`). Every dock change goes through its pure operations, then `DockSpace` reconciles widgets with the model: a node keeps its widget while its `DockNode::id` lives (a `DockStack` or a `Splitter` tagged `dock`), new nodes get new widgets, dead nodes' widgets are removed, panels are `moveTo`'d into their stack at their tab index. So untouched stacks and splitters keep their state, and a panel's content is never rebuilt.
- **Node ids.** `DockNode::id` (`DockNodeId`, `std::uint64_t`) is a runtime identity, unique within a layout (`DockLayout::nextId`), never saved; parsing assigns fresh ids. `restoreLayout` carries ids over before it reconciles, so restoring the same layout reuses every widget: a parsed stack takes the id of the live stack holding its first panel (once), a parsed split the id of the live split at the same tree path with the same orientation, a parsed float the live float whose first panel matches (P26).
- **Placement semantics** (`dockPanelAt`). The panel is first taken out of wherever it is (an emptied stack goes, a one-child split collapses). Center: inserted into the target stack at the tab index (npos: the end), and made current. A side on a stack whose parent split has the matching orientation (Left/Right: Horizontal; Top/Bottom: Vertical): a new stack is inserted as the sibling before (Left/Top) or after (Right/Bottom), taking `fraction` of the target's weight. Otherwise (other orientation, or the target is a root): the target is wrapped in a new split, `[new, target]` (Left/Top) or `[target, new]` (Right/Bottom), weights `fraction` and `1 - fraction`. `fraction` is clamped to [0.05, 0.95]. A target that is the panel's own stack holding only that panel is refused (no-op, false). The area root as target with a side is the "dock across the whole area edge". The side rules apply to any target node, a stack or a split (Center only to stacks) (P15). An operation whose result would nest deeper than `kMaxDockDepth` 64 (the parser's limit) is refused, so every saved layout parses (P13).
- **Normalisation** (`normalizeDock`, after every operation and every parse): empty stacks are removed (the main root may stay an empty stack, the empty dock space); splits with no children are removed, with one child are replaced by it; a split child with its parent's orientation is flattened into it (its children's weights multiplied by its weight); weights that are not finite or not positive become the mean of the valid ones (1 when none is), then all sum to 1; a `current` not in its stack becomes the first panel; a panel id seen twice keeps its first occurrence (main tree depth-first, then floats in order) and loses the others; `closed` entries also in a tree are dropped; a `maximized` id not in the main tree is cleared; floats with no panel are removed.
- **Text format** (design §6 "Layout persistence": human-readable, survives unknown ids). UTF-8, one item per line, two spaces of indentation per tree level, `#` comments and blank lines ignored. Lines:
  - `dock 1` (first item: the version; a higher version parses with a warning, unknown things being skipped)
  - `main` (the main area; its tree is indented below it)
  - `split horizontal|vertical <w1> <w2> ...` (one weight per child, decimals; children indented below)
  - `tabs [current=<id>]` (its panels indented below)
  - `panel <id> [state=<string>]` (the host's state string for that panel, `DockPanel::setStateSaver`)
  - `float x=<int> y=<int> w=<int> h=<int> [os] [desktop=<int>,<int>]` (a floating area in main-window layout units, its tree below; `os` and `desktop` are 2c-2's and kept through 2c-1: parse, serialise, restore as a frame and save keep `osWindow` and `desktopPos`, and moving or resizing a frame changes only its rect; P27)
  - `closed <id> [state=<string>]` (a closed panel's saver output, so its state survives; P14); `maximized <id>`
  - An id or string is a bare token of `[A-Za-z0-9_.:/-]` or a double-quoted string with `\"`, `\\` and `\n` escapes. Unknown keys (`key=value`) are ignored; an unknown line keyword skips that line and its indented block with a warning. Errors (bad indentation, a missing number, a weight count that differs from the children, nesting deeper than 64 levels, no `dock` line, a `panel` outside `tabs`) make the parse fail with every error's line number. Weights are written with four decimals (`0.2500`), rects as integers, ids bare when they can be, quoted otherwise. The writer emits `dock 1`, `main`, the floats back to front, then `closed` and `maximized`.
- **Placeholders.** The model keeps ids that have no registered panel. The widget tree skips them (a stack whose panels are all absent is not built; a split's weights are re-normalised over its built children), `saveLayout` writes them back, and a later `addPanel` with such an id lands at its placeholder place, ignoring its `DockPlacement`. `forgetPanel(id)` drops a placeholder.
- **Panels.** `DockPanel` is a vertical `BoxLayout` (its children are the content) with a stable id, title, icon, closable (default true), floatable (default true) and detachable (default false: the user's opt-in, `panel.setDetachable(true)`, overall design §6.3; 2c-1 stores it, 2c-2 acts on it). Closing a tab (its close button, a middle click, `close()`, the tab menu) asks `setCanClose` (false keeps it), moves the panel into the DockSpace's hidden parking child, records its place and emits `closed`; `showPanel` puts it back at that place (if that stack is gone: beside its last neighbour id, else its default placement). A panel removed by user code (`remove()`) leaves the model through its `destroyed`; a user `moveTo` of a panel to a non-dock parent unregisters it (`childDetached` outside a reconcile). The reconcile sets a flag and `childDetached` is ignored while it runs (its own moves). Hosts never add pages to a DockStack directly (documented) (P17).
- **Stacks.** A `DockStack` is a `TabView` whose pages are `DockPanel`s; the tab shows the panel's title and icon and a close button when closable. The stack holding focus (or the last one that did) is the active one: its `TabBar` is tagged `active`. Double-clicking a tab toggles maximise. A press on a stack's empty tab-strip area that moves past `kDragThreshold` drags the whole stack (all its panels, order and current kept). Ctrl+Tab, Ctrl+Shift+Tab, Ctrl+PageDown and Ctrl+PageUp cycle the active stack's tabs (TabView); physical Ctrl on every platform, Apple included (Cmd+Tab is the OS app switcher; Safari and Xcode use Ctrl+Tab) (P8). Inside a DockFrame every stack's empty tab-strip area moves the frame instead (Floating, P25).
- **Splits** are plain `Splitter`s tagged `dock`, children stretch 0, so a resize scales the panes by their weights; the reconcile calls `setSizes(weights)` only when the model's weights differ from what the splitter last reported; a user drag's or key's `sizesChanged` writes the normalised sizes back as weights. The `sizesChanged` that follows the DockSpace's own `setSizes` (splitter.hpp: it fires after every applied `setSizes`) is ignored, so clamped sizes never overwrite saved weights, and a write-back that changes no weight by more than 1e-4 emits no `layoutChanged` (P16). A stack's `layout().minSize` is its panels' largest `minSize` plus the tab bar's height, set by the reconcile.
- **Ownership** (P18). `DockArea::space()` is a pointer the DockSpace sets (a frame's area is not under the DockSpace, nor are 2c-2's OS-window areas). The DockSpace's children are the top node's widget and its hidden parking child. Its frames and its drop overlay live in the window's overlay: the DockSpace removes them in its destructor (no user code) and moves them in `windowChanged`, as Dropdown does with its list.
- **Maximise.** `setMaximized(panel)` is model state: the reconcile builds only that panel's stack, parking the other panels (hidden, same window); restore rebuilds the tree, the splitters getting their saved weights back. No splitter pane is ever hidden for it.
- **Drop targets** (design §4 "drop targets unclear", §9 "visual details … builder's call"). Unity's zones plus explicit markers:
  - Hit order at a drag position: a marker under the pointer; else a stack's tab bar → Center at `TabBar::insertionIndexAt` (tab bars win over the edge zone, so the top row's bars are reachable all over; Task 7 review I2); else the area edge (within `kEdgeZone` 16 of the area's bounds, when the area holds more than the dragged panels) → that side of the area root, fraction `kEdgeFraction` 0.25; else a stack's content → the nearest edge whose normalised distance is below `kSideZone` 0.25 (ties: Left, Right, Top, Bottom) at fraction `kSplitFraction` 0.5, otherwise Center.
  - Markers (size `kMarkerSize` 32, touch `kTouchMarkerSize` 44, gap `kMarkerGap` 8): five around the hovered stack's content centre (Center, and the four sides one marker plus gap away), and four at the area's edge midpoints, inset by the gap.
  - Feedback: a `DockDropOverlay` in the window's overlay (never hit-test visible) draws the preview rectangle (the target node's rect cut to the fraction on that side, the stack content for Center, the insertion caret in the tab bar through `TabBar::setInsertIndicator`) and the markers (part `markerHot` for the one in use). Nothing accepted (a refused target): no preview, the session shows `NotAllowed`.
  - Refused: the dragged panel's own single-panel stack (any side or Center), Center on the content of its own multi-panel stack (its tab bar still reorders by index; P20), a whole-stack drag onto itself, data from another DockSpace.
  - Overlay lifetime and order (P21): one `DockDropOverlay` per window per drag, created at the first dock `dragOver` there (accepted or not), emptied (no preview, no markers) while no area of the window accepts the drag (`dragLeave`, a refused position, the drop), and removed at the end of the drag (from its own `afterLayout()`, told by an internal end-of-drag hook of the session that fires on every end path) and by the DockSpace's teardown, so moving between areas or over refused positions creates nothing. The overlay's order is the frames, then the DockDropOverlay, then everything else (popups, dialogs, toasts, the DragPreview).
- **Floating in a window.** A dock drag released over no target, inside or outside the window (`DragResult` with `cancelled` false), floats its panels in a `DockFrame`: an overlay child inserted after the other frames and before every other overlay child (popups, dialogs and toasts stay above), holding a floating `DockArea`. Its rect: top-left at the release point minus `kGrabOffset` {20, 12}, size the panel's last floating size, else the larger of its measure and `kDefaultSize` {320, 240}; clamped into `Window::contentRect()` c so that its tab strip stays reachable (also when the window shrinks): y in [c.y, c.y + c.h - `kKeepVisible`], x in [c.x - w + `kKeepVisible`, c.x + c.w - `kKeepVisible`], `kKeepVisible` 32. A frame is a Canvas child of the overlay (top-left anchors, offsets = its rect minus `contentRect()`'s origin, preferred size = its size); the clamp after a window shrink runs from the frame's `afterLayout()` (arrange only records the overlay's rect), never from `arrange` (P23). Dragging the empty tab-strip area of any stack in a frame moves the frame: its own captured gesture, not a drag session (P25); edges (`kResizeZone` 6, touch 12) and corners resize it (cursors `ResizeH`, `ResizeV`, and the new `ResizeNWSE`, `ResizeNESW`), never below its content minimum; a press anywhere in a frame raises it among the frames: input.cpp's Down path (before dispatch, no user code) raises the DockFrame holding the hit target through an internal hook in `dock_detail.hpp`, since a Down a child consumes never bubbles to the frame (P24). Escape during a frame move or resize restores the start rect (`cancelPointerGesture`; P10). While a frame moves, the markers (not the zones) of the areas under the pointer show (from their `dropSpotAt`, the frame itself skipped), and releasing on one docks the whole frame there (`dockFloatAt`), as Visual Studio does, so a plain move never docks by accident. Float from the tab menu floats at the stack's current rect (the panel's last floating size when remembered), clamped (P25). A non-floatable panel released over no target stays where it was (`finished` Ignore leaves the model as it was). 2c-1 floats every panel in-window; 2c-2 sends detachable ones to OS windows where the platform allows.
- **Dock back.** Each panel remembers its last docked place in the main area (stack node id, tab index, and the ids of its stack neighbours). `dockBack(panel)` returns it there (if that stack is gone: beside a remembered neighbour, else the default placement).
- **Tab context menu.** By default a tab's context click (and the Menu key on a focused tab bar) shows a built-in Menu: Maximize/Restore, Float, Dock Back, Close (each disabled when it does not apply). `setTabMenuBuilder(fn)` replaces its content: `fn(Menu&, DockPanel&)` fills it on every open. 2c-2 appends "Dock To...".
- **Drag result.** `DragResult` gains `bool cancelled` (Escape, Back, gamepad B, a pointer Cancel, `cancelDrag`, the window closing) and `Vec2 pos` (the end point, always set: in `window`'s layout units when `window` is set, otherwise in the origin window's, the window the drag started in, possibly outside its area; P22), so a source can tell "released over nothing" from "cancelled" and where, also for a release outside the window.
- **Cursor ownership** (notes, From Layer 2a). While a mouse or pen holds a live capture, its window shows the capturer's `cursor()`, wherever the pointer is; hover changes of that pointer do not set the cursor; `refreshCursor()` of the capturer applies even when it is not hovered. When the capture ends (release, Cancel, dropped) the hovered widget's cursor returns. The drag session's own cursor rule (Arrow or NotAllowed) still wins during a drag.
- **Splitter keyboard and re-show** (notes). A Splitter is focusable but skips Tab unless `setTabStop(true)`; a pointer press on a handle never takes focus (it makes that handle current for later keys), so a resize never blurs the widget being typed in (P4); `focusHandle(i)` focuses it with that handle current. While focused: Left/Right (Up/Down when vertical) move the current handle by `kKeyStep` 8, PageUp/PageDown by `kKeyPageStep` 64, Home/End to the limits, Tab with a tab stop moves to the next handle before leaving; each key that changed the sizes emits `handleMoved` then `sizesChanged`. The focused handle uses the `handle` part's Focused state (rule `Splitter::handle:focus`). A pane shown again gets its desired size back, the other visible panes giving way in proportion to their desired sizes (stretch panes first), so a drag or `setSizes` while a pane was hidden no longer leaves it at its minimum. An un-hovered handle fades out: the last lit handle keeps the animated part style until its transition ends (moving straight from one handle to another still snaps the first, documented).
- **Toolbar overflow** (notes). Without wrap, when the items do not all fit, a `ToolbarOverflow` button (focusable, a chevron, last) appears at the end, and the items that do not fit entirely before it are hidden (not painted, not hit) rather than clipped; its Menu lists the hidden ToolButtons' commands in order (`Menu::addCommand`, so their state follows); other hidden widgets are not listed (documented). Layout rule (P5): `arrange` places the items that do not fit at an empty rect (not painted, not hit, skipped by the arrows: their `visibleBounds()` is empty; never `setVisible`) and records the need; the button is created, moved last, shown and hidden only from `afterLayout()`; it is a square of the line's cross size. Its Menu follows the Dropdown pattern (created on open in the window's overlay, removed by `~Toolbar`, moved by `windowChanged`; P6). The arrow keys reach the overflow button; Enter, Space, Down or a click opens the menu from the keyboard or pointer.
- **Press-drag-release menus** (notes, 2a-2 out of scope). A press on a MenuBar title opens its menu; while the button is held, moving over the open chain hovers its items (submenus open on hover as usual) and over another title switches menus; releasing over an enabled item activates it; releasing on the title, over a disabled item or a separator, or outside the chain leaves the menu open. A secondary-button press that opens a context menu does the same, except that the release activates only after the pointer moved more than `kDragThreshold` since the press. Mechanism (P7): the press is captured by its target (input.cpp's Down path), so when a press opens a menu the window hands that pointer's live capture to the chain's root Menu (the old capturer gets PointerAction::Cancel, as a drag start does); the Menu hovers across its chain and the MenuBar titles and handles the Up. The Menu's cursor (Arrow) shows meanwhile (cursor ownership).
- **Native popup windows** (2a-2 "revisit in 2c"): still no. Menus, dropdowns and dialogs stay in the window's overlay; 2c-2's only borderless OS window is the drag preview.
- **Out of scope, recorded:** OS-window tear-off, re-docking across windows, platform capabilities, the Wayland mode and multi-display restore (2c-2); a central "document" area distinct from panels; per-panel toolbars built in (a panel holds a Toolbar like any widget); tab groups pinned or coloured; animated dock transitions (Layer 3); a TreeModel membership query and TreeView's incremental row index (notes: neither is needed by docking; they stay with 2d's file browsers).

---

## File Structure

```
include/widgetbox/widget.hpp        childDetached hook; Role additions
include/widgetbox/backend.hpp       Cursor::ResizeNWSE, ResizeNESW
include/widgetbox/drag_drop.hpp     DragResult::cancelled, pos
include/widgetbox/splitter.hpp      keyboard resizing, setTabStop, focusHandle, kKeyStep, kKeyPageStep
include/widgetbox/toolbar.hpp       overflow button and menu
include/widgetbox/tab_bar.hpp       (new) TabInfo, TabBar, TabView
include/widgetbox/dock_layout.hpp   (new) DockSide, DockNodeId, DockNode, DockFloatState, DockLayout, DockParseError,
                                    parse/serialize, operations
include/widgetbox/dock.hpp          (new) kDockPanelFormat, DockDragData, DockPlacement, DockDropSpot, DockPanel,
                                    DockStack, DockArea, DockFrame, DockSpace
include/widgetbox/widgetbox.hpp     includes the new headers
src/core/number_detail.hpp          (new) decimalToFloat moved from theme_parse.cpp
src/core/tab_bar.cpp, tab_view.cpp, dock_layout.cpp, dock_space.cpp, dock_drag.cpp, dock_frame.cpp,
  dock_detail.hpp (DockDropOverlay)  (new)
src/core/widget.cpp, input.cpp, dialog.cpp, splitter.cpp, toolbar.cpp, menu.cpp, menu_bar.cpp, drag_drop.cpp,
  theme_parse.cpp, themes_builtin.cpp
src/sdl3/platform.cpp (the two new cursors)
CMakeLists.txt (library sources are listed; tests are globbed), tests/CMakeLists.txt (src/core include path, P1),
  examples/editor_shell/main.cpp,
  examples/CMakeLists.txt (comment), examples/theme_switcher/themes/widgets.wbtheme
tests/core/test_tab_bar.cpp, test_dock_layout.cpp, test_dock_space.cpp, test_dock_drag.cpp, test_dock_float.cpp,
  test_dock_persist.cpp (new); test_input.cpp, test_tree.cpp, test_dialog.cpp, test_menu_bar.cpp, test_menu.cpp,
  test_splitter.cpp, test_toolbar.cpp, test_drag_drop.cpp, test_theme_file_examples.cpp
README.md, docs/guides/theming.md, docs/superpowers/notes/2026-10-21-layer1a-followups.md
```

---

### Task 1: Core follow-ups: the capturer owns the cursor, moveTo residuals, childDetached

**Files:**
- Modify: `include/widgetbox/widget.hpp`, `src/core/widget.cpp` (`reparent`, `removeNow`), `src/core/input.cpp` (`setHover`, capture start and end), `src/core/dialog.cpp` or `widget.cpp` (the aborted cross-window move), `include/widgetbox/splitter.hpp` (drop the cursor limitation sentence; Task 1 owns it, Task 2 touches only the keyboard and fade-out sentences; P3), `tests/CMakeLists.txt` (add `${PROJECT_SOURCE_DIR}/src/core` to `widgetbox_core_tests`' private include directories, so tests can include internal headers; P1), `tests/core/test_menu_bar.cpp` (`#include "menu_detail.hpp"` instead of the hand declaration)
- Test: `tests/core/test_input.cpp`, `tests/core/test_tree.cpp`, `tests/core/test_dialog.cpp`

**Interfaces:**
- Consumes: `Window::setHover`, `Window::captures_`, `Widget::refreshCursor`, `Widget::reparent`, `Widget::moveTo`'s cross-window path (the `modalLost` call, widget.cpp:189), `Widget::hoverWithinChanged`.
- Produces (widget.hpp):
  - protected `virtual void childDetached(Widget& child) {}`: called on the old parent after `child` left it, by `moveTo` (another parent, not a same-parent reorder) and by removal (before the child's teardown; not when the parent itself is dying). Must run no user code and must not throw; a widget that owes a signal requests `afterLayout()`. `TabView` (Task 4) relies on it.
  - Documented behaviour: cursor ownership (Decisions); a same-window `moveTo` that keeps the hover inside the moved subtree calls `hoverWithinChanged(false)` on the old ancestors that no longer hold the hovered widget and `true` on the new ones, innermost first (the paragraph saying it does not is rewritten).
- Produces (behaviour): a cross-window `moveTo` that aborts after an open Dialog in the subtree was rejected hides that Dialog when it is still closed (`setVisible(false)`, no extra `finished`); one a handler re-opened stays (P2).

- [ ] **Step 1: Write the failing tests:**
  - test_input.cpp (a `CursorBox` test widget whose `cursor()` is `ResizeH`, beside a Button-like widget whose cursor is `Hand`; FakePlatform):
    - "a captured drag keeps the capturer's cursor outside its bounds": Down on the box, Move over the Hand widget: `cursor == ResizeH`; Up there: `cursor == Hand`.
    - "refreshCursor of a capturer applies while the pointer is outside it": the box changes its answer to `ResizeV` and calls `refreshCursor()` mid-drag outside it: `ResizeV`.
    - "a dropped capture hands the cursor back to the hover": hide the box mid-drag: the cursor is the hovered widget's.
    - "a drag session's cursor still wins over the capturer's" (a 2b-2 drag source over no target: `NotAllowed`).
  - test_tree.cpp: "a same-window moveTo that keeps the hover inside updates hoverWithinChanged": a hovered leaf in subtree S under A, `S.moveTo(B)`: A got `false`, B got `true`, S's own widgets were not told, each once.
  - test_dialog.cpp: "an aborted cross-window moveTo hides the rejected dialog": a subtree holding an open Dialog is moved to another window; the dialog's `finished` handler calls `newParent.remove()`, so a refusal holds and the move no longer applies (moving the subtree itself from there would throw: a nested move); `moveTo` returns false; `dialog.visible() == false`, `isOpen() == false`, `finished` ran once. A second case: a `finished` handler that re-opens the dialog leaves it open and visible (the abort path hides only lost dialogs still closed; P2).
  - test_tree.cpp: "childDetached is called on the old parent for moveTo and removal but not for a reorder or a dying parent".
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_input.cpp,*test_tree.cpp,*test_dialog.cpp"`: the cursor and hover cases fail; `childDetached` does not compile.
- [ ] **Step 3: Implement** as specified (`setHover` sets the cursor only for a pointer with no live capture; a new capture sets the capturer's cursor; its end re-applies the hover's).
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), the files above plus `*test_splitter.cpp,*test_table_view.cpp,*test_drag_drop.cpp,*test_menu_bar.cpp`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_input.cpp,*test_tree.cpp,*test_dialog.cpp"`.
- [ ] **Step 5: Commit.** `fix(core): the capturing widget owns the cursor; hoverWithin after a same-window moveTo; an aborted move hides a rejected dialog; childDetached hook`

---

### Task 2: Splitter keyboard resizing, re-shown pane sizes, handle fade-out

**Files:**
- Modify: `include/widgetbox/splitter.hpp`, `src/core/splitter.cpp`, `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`
- Test: `tests/core/test_splitter.cpp`

**Interfaces:**
- Consumes: Task 1 (cursor ownership: the drag cursor case needs no Splitter code), 2a-2 `Splitter` (`desired_`, `handleRect`, `setHover`, `active_`).
- Produces (splitter.hpp): `bool focusable() const override` (true while there is a handle); `bool skipsTab() const override` (true unless the tab stop is on); `Splitter& setTabStop(bool)` (default false), `bool tabStop() const`; `bool focusHandle(std::size_t handle)` (focuses the splitter with that handle current; false for an out-of-range handle or when focus was refused); `std::optional<std::size_t> currentHandle() const`; `static constexpr float kKeyStep = 8, kKeyPageStep = 64;`; key handling and re-show per Decisions; the header's "Keyboard resizing is deferred" and "does not fade out" sentences are replaced (the cursor sentence is Task 1's; P3). A pointer press on a handle makes it current without taking focus (P4).
- Built-in rule (and widgets.wbtheme; the triple `{"Splitter", "", "handle"}` exists already, no new triple): `Splitter::handle:focus {background handleHover}` (`alpha($primary, 40%)`).

- [ ] **Step 1: Write the failing tests** (test_splitter.cpp; a horizontal splitter 406 wide, two panes min 50, handle 6):
  - "focusHandle then the arrows move that handle": `focusHandle(0)`, Right: `sizes()[0]` rises by 8, `handleMoved(0)` and `sizesChanged` once each; PageDown: by 64; End: pane 1 at its minimum; Home: pane 0 at its minimum; a key at a limit emits nothing.
  - "the splitter is not a Tab stop unless setTabStop(true)", and with it Tab moves from handle 0 to handle 1 before leaving a three-pane splitter.
  - "focusHandle focuses that handle and refuses an out-of-range one".
  - "a handle press keeps focus where it was and makes that handle current": a focused TextField beside the splitter keeps focus through a drag of handle 1; with `setTabStop(true)`, Tab then focuses the splitter with handle 1 current and Right moves handle 1 (P4).
  - "a pane shown again gets its desired size back after a drag while it was hidden": panes 100, 200 (stretch 1), 100 in 412; hide the middle; drag the remaining handle by +50; show the middle: its size is 200, the others give way in proportion, all at least their minimum.
  - "setSizes while a stretch pane is hidden keeps its size for when it is shown".
  - "an un-hovered handle fades out": theme transition 0.2 s; hover a handle, `update(0.3)`, move onto a pane; after `update(0.1)` the handle's painted background lies strictly between the hover and resting colours; after `update(0.3)` it is the resting one.
  - "a focused handle uses the Focused part style".
  - "the cursor stays ResizeH while a handle drag leaves the splitter" (Task 1's rule, asserted here).
  - "removing the splitter from a sizesChanged handler after a key is safe" (ASan; CHECK the parent has no children).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `Splitter::focusHandle`.
- [ ] **Step 3: Implement** as specified, plus the rule in all three places.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_splitter.cpp,*test_theme_file_examples.cpp,*test_focus.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_splitter.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): Splitter keyboard resizing, re-shown panes keep their size, handles fade out`

---

### Task 3: Toolbar overflow menu and press-drag-release menus

**Files:**
- Modify: `include/widgetbox/toolbar.hpp`, `src/core/toolbar.cpp`, `include/widgetbox/menu.hpp`, `src/core/menu.cpp`, `src/core/menu_bar.cpp`, `src/core/menu_detail.hpp`, `src/core/input.cpp` (the capture handover to the opened Menu; P7), `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`
- Test: `tests/core/test_toolbar.cpp`, `tests/core/test_menu_bar.cpp`, `tests/core/test_menu.cpp`

**Interfaces:**
- Consumes: 2a-2 `Toolbar` (`flow`, `childClipRect`, `tabStop`), `ToolButton::command()`, `Menu` (`addCommand`, `showBelow`, `clear`, `aboutToOpen`), `MenuBarItem`, `Menu::hoverItem`/`activateItem`, `kDragThreshold`.
- Produces (toolbar.hpp): `class ToolbarOverflow : public Widget` (typeName `"ToolbarOverflow"`, `Role::ToolButton`, focusable, a square of the line's cross size, created by the Toolbar from `afterLayout()` as its last child on first need and kept last there, hidden while everything fits or with wrap; never created or shown from `arrange`; its tooltip is "More"; P5); `ToolbarOverflow* Toolbar::overflowButton() const` (null before first need); `Menu* Toolbar::overflowMenu() const` (the menu it opens, in the window's overlay; rebuilt in `aboutToOpen`); `std::vector<Widget*> Toolbar::overflowItems() const` (the items hidden for lack of room, in order, as of the last layout: arranged at an empty rect, not `setVisible(false)`; P5). The overflow Menu follows the Dropdown pattern (P6). The header's "until the overflow menu (Layer 2c)" sentence is replaced by the Decisions rule.
- Produces (behaviour): press-drag-release per Decisions, for MenuBar titles and context menus.
- Built-in rules (and widgets.wbtheme, triple `{"ToolbarOverflow", "", ""}`): `ToolbarOverflow` takes the four `ToolButton` rules (base, hover, pressed, disabled).

- [ ] **Step 1: Write the failing tests:**
  - test_toolbar.cpp (a toolbar 140 wide, six ToolButtons of 32 bound to commands c0..c5, spacing 2, padding 2):
    - "a toolbar too narrow for its buttons shows an overflow button listing the hidden commands": after `update(0)` (two layout rounds) `overflowButton()` is non-null with a non-empty `visibleBounds()` (32 wide: 3 x 32 + 2 x 2 + 2 + 32 = 134 <= 136), `overflowItems()` is the buttons for c3..c5 (each with an empty `visibleBounds()`, none partly painted), the opened menu's items read c3..c5's labels; activating the second triggers c4 once.
    - "the overflow button is reached by the arrow keys and opens its menu with Enter or Down": Right from c2's button focuses the overflow button; Enter opens the menu with its first item focused.
    - "no overflow button when everything fits or with wrap".
    - "a hidden command's state follows into the overflow menu" (c4 disabled: its item is disabled).
    - "removing the toolbar while its overflow menu is open is safe" (ASan; CHECK the overlay holds no open menu).
  - test_menu_bar.cpp: "pressing a title and releasing over an item activates it" (Down on File, Moves into the menu onto Save, Up: Save triggered once, menu closed); "releasing over the title keeps the menu open"; "a press-drag onto another title switches menus"; "releasing over a disabled item or a separator triggers nothing and keeps the menu open".
  - test_menu.cpp: "a right press that opens a context menu and is released over an item after moving activates it"; "a right click without moving leaves the context menu open".
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `Toolbar::overflowButton`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_toolbar.cpp,*test_menu_bar.cpp,*test_menu.cpp,*test_popup.cpp,*test_theme_file_examples.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_toolbar.cpp,*test_menu_bar.cpp,*test_menu.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): toolbar overflow menu; press-drag-release for menu bar and context menus`

---

### Task 4: TabBar and TabView

**Files:**
- Create: `include/widgetbox/tab_bar.hpp`, `src/core/tab_bar.cpp`, `src/core/tab_view.cpp`, `tests/core/test_tab_bar.cpp`
- Modify: `include/widgetbox/widget.hpp` (Role), `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Task 1 (`childDetached`), 2b-2 (`startDrag`, `DragData`, `DragOptions`, `kDragThreshold`, `kLongPressSeconds`, `kLongPressSlop`), `Menu` (overflow list), `TextCache`/`detail::measureText`, `PointerEvent::clicks`.
- Produces (widget.hpp): `Role` appends `TabBar, TabView, DockArea, DockStack, DockPanel, DockFrame` after `GridView`.
- Produces (tab_bar.hpp):
  - `struct TabInfo { std::string text; std::optional<Icon> icon{}; bool closable = false; std::string tooltip{}; };`
  - `class TabBar : public Widget`: `TabBar();` `std::size_t addTab(TabInfo)` (returns its index), `void insertTab(std::size_t index, TabInfo)`, `void removeTab(std::size_t index)`, `void setTab(std::size_t index, TabInfo)`, `const TabInfo& tab(std::size_t) const`, `std::size_t count() const`, `TabBar& setCurrent(std::size_t)`, `std::optional<std::size_t> current() const`, `void moveTab(std::size_t from, std::size_t to)`, `TabBar& setMovable(bool)` (default true), `TabBar& setDragOutEnabled(bool)` (default false), `TabBar& setInsertIndicator(std::optional<std::size_t>)` (draws part `insert` before that index), `Rect tabRect(std::size_t) const` (window units, after the strip's scroll), `std::optional<std::size_t> tabAt(Vec2 windowPoint) const`, `std::size_t insertionIndexAt(Vec2 windowPoint) const` (by tab midpoints), `Rect stripRect() const`; `Signal<std::optional<std::size_t>> currentChanged; Signal<std::size_t, std::size_t> tabMoved; Signal<std::size_t> closeRequested, tabDoubleClicked; Signal<std::size_t, DragData&, DragOptions&> dragStarting;` with `onCurrentChanged`, `onTabMoved`, `onCloseRequested`, `onTabDoubleClicked`, `onDragStarting`; `setTooltip` re-declared; `static constexpr float kMinTabWidth = 64, kMaxTabWidth = 240, kDragOutDistance = 12;`. typeName `"TabBar"`, `Role::TabBar`, focusable (one Tab stop), `styleParts()` `{"tab", "close", "indicator", "overflow", "insert"}`. Programmatic changes emit nothing; user gestures emit.
  - Behaviour: tabs left to right at their measured width (text, icon, a close button when closable) clamped to [kMin, kMax]; when they do not fit they shrink towards `kMinTabWidth`, then the strip scrolls (wheel, and the current tab is kept in view) and an overflow chevron (part `overflow`) at the right opens a Menu of every tab (`addAction` items, no check mark: action items have no check state; P9) that selects; the Menu follows the Dropdown pattern (created on open, removed by `~TabBar`, moved by `windowChanged`; P6). A press selects (mouse and pen on Down, touch on a tap); a double click emits `tabDoubleClicked`; a middle click or the close button emits `closeRequested` (the bar removes nothing). While movable, a horizontal press-drag past `kDragThreshold` moves the tab live along the bar, `tabMoved` at the release; Escape mid-reorder puts the tab back with no `tabMoved` (`cancelPointerGesture`; P10). With drag-out enabled, a pointer moving more than `kDragOutDistance` across the bar (or past its ends) emits `dragStarting(index, data, options)`; when data then holds a format, the bar calls `startDrag` (the reorder ends, the tab returns to its place). Touch: a long press (`kLongPressSeconds` within `kLongPressSlop`) starts that drag-out at once; a quicker swipe scrolls the strip. Keys while focused: Left/Right (wrapping), Home, End select; Delete or Primary+W emits `closeRequested` for a closable current tab (Cmd+W on Apple); the Menu key opens the bar's context menu at the current tab's rect (`showContextMenuAt`).
  - `class TabView : public Widget`: `TabView();` `template <class T, class... A> T& addPage(TabInfo info, A&&... args)`, `bool adoptPage(Widget& page, TabInfo info, std::size_t index = npos)` (a `moveTo`; false when it refuses), `Widget* page(std::size_t) const`, `std::size_t pageCount() const`, `std::size_t indexOfPage(const Widget&) const` (npos when not a page), `TabView& setCurrent(std::size_t)`, `std::optional<std::size_t> current() const`, `Widget* currentPage() const`, `TabView& setPageInfo(std::size_t, TabInfo)`, `TabBar& bar()`; `Signal<std::optional<std::size_t>> currentChanged;` with `onCurrentChanged`; `setTooltip` re-declared. The bar is child 0, pages follow in tab order; only the current page is visible; children added other than through `addPage`/`adoptPage` are not laid out (documented). A page leaving (`childDetached`, destroyed) drops its tab; the current page leaving selects the next tab (else the previous), `currentChanged` from `afterLayout()`. Ctrl+Tab, Ctrl+Shift+Tab, Ctrl+PageDown and Ctrl+PageUp (physical Ctrl on every platform; P8) bubbled from inside cycle the pages. typeName `"TabView"`, `Role::TabView`.
- Built-in rules (and widgets.wbtheme, triples `{"TabBar", "", ""}`, `{"TabBar", "", "tab"}`, `{"TabBar", "", "close"}`, `{"TabBar", "", "indicator"}`, `{"TabBar", "active", "indicator"}`, `{"TabBar", "", "overflow"}`, `{"TabBar", "", "insert"}`, `{"TabView", "", ""}`):
  - `TabBar {background background, border border, borderWidth 1}` (a bottom line, as `TableHeader`)
  - `TabBar::tab {foreground textMuted, radius radiusSm, padding {itemPadX, itemPadY, itemPadX, itemPadY}, focusRing {palette.focusRing, 2, -2}}`; `:hover {background highlight, foreground text}`; `:pressed {backgroundMix pressMix}`; `:checked {background surface, foreground text}` (no `TabBar.active::tab` rule: it would repeat this one; the active stack shows through `TabBar.active::indicator`; P11)
  - `TabBar::indicator {background textMuted}` (2 units under the current tab); `TabBar.active::indicator {background primary}`
  - `TabBar::close {foreground textMuted, radius radiusSm}`; `TabBar::close:hover {background highlight, foreground text}`
  - `TabBar::overflow {foreground textMuted}`; `TabBar::insert {background primary}` (a 2-unit caret)
  - `TabView {background surface}`

- [ ] **Step 1: Write the failing tests** (`test_tab_bar.cpp`; MonoTestFont, window 400x200):
  - "tabs lay out left to right at their measured widths": three tabs; `tabRect(1).x == tabRect(0).x + tabRect(0).w`; `tabAt` of each centre gives its index; `insertionIndexAt` left of tab 1's midpoint gives 1, right of it 2.
  - "a click selects a tab and currentChanged fires once"; `setCurrent` emits nothing.
  - "Left and Right on the focused bar move the current tab, Home and End".
  - "Ctrl+Tab and Ctrl+Shift+Tab cycle a TabView's pages from inside a page, and Ctrl+PageDown too" (with `appleModifiers()` on as well: Ctrl, not Cmd; P8).
  - "the close button and a middle click request closing a closable tab": `closeRequested(1)`, `count()` unchanged.
  - "dragging a tab along the bar reorders it and emits tabMoved at the release": tab 0 dragged past tab 1's midpoint: `tabMoved(0, 1)` once, at the Up; `current()` follows the tab.
  - "Escape during a tab reorder puts the tab back" (no `tabMoved`, order unchanged; P10).
  - "dragging a tab out of the bar asks dragStarting and starts a drag when data was set": a 20-unit downward move: `dragStarting(0, ...)`; with a format set `ctx.dragActive()`; without one no drag and the tab stays.
  - "too many tabs shrink to the minimum width, then the strip scrolls and the overflow menu lists every tab": 30 tabs in 400 units: widths `kMinTabWidth`, the overflow part shows, the menu has 30 items (no check mark; P9), picking item 25 makes tab 25 current and its `tabRect` lies inside `stripRect()`.
  - "the wheel scrolls an overflowing strip".
  - "a touch long press on a tab starts a drag and a quick swipe scrolls the strip" (Down, `update(0.6)`, a 20-unit Move → `dragStarting`; a quick 40-unit swipe → strip scrolled, no drag, no selection change; a tap selects).
  - "TabView shows only the current page and adoptPage moves an existing widget in": the adopted widget keeps its address and children.
  - "removing the current page selects the next one" (`page.remove()`, `update(0)`: `current() == 1` of the remaining, `currentChanged` once).
  - "removing the TabView from a currentChanged handler is safe" (ASan; CHECK the parent has no children after `update(0)`).
  - "removing the TabBar while its overflow menu is open is safe" (ASan; CHECK the overlay holds no open menu; P6).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `widgetbox/tab_bar.hpp`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_tab_bar.cpp,*test_theme_file_examples.cpp,*test_hostile_macros.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_tab_bar.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): TabBar with reordering, drag-out, overflow and touch; TabView`

---

### Task 5: The dock layout model and its text format

**Files:**
- Create: `include/widgetbox/dock_layout.hpp`, `src/core/dock_layout.cpp`, `src/core/number_detail.hpp`, `tests/core/test_dock_layout.cpp`
- Modify: `src/core/theme_parse.cpp` (uses `number_detail.hpp`), `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: `Orientation` (widgets.hpp), `Rect`, `Vec2`; `decimalToFloat` (moved).
- Produces (dock_layout.hpp):
  - `enum class DockSide { Center, Left, Right, Top, Bottom };` `using DockNodeId = std::uint64_t;`
  - `struct DockNode { enum class Kind { Tabs, Split }; Kind kind = Kind::Tabs; DockNodeId id = 0; Orientation orientation = Orientation::Horizontal; std::vector<DockNode> children; std::vector<float> weights; std::vector<std::string> panels; std::string current; };`
  - `struct DockFloatState { DockNode root; Rect rect; bool osWindow = false; std::optional<Vec2> desktopPos{}; };`
  - `struct DockLayout { DockNode main; std::vector<DockFloatState> floats; std::vector<std::string> closed; std::string maximized; std::map<std::string, std::string> panelState; DockNodeId nextId = 1; };`
  - `struct DockParseError { int line = 0; std::string message; bool warning = false; };`
  - `std::string serializeDockLayout(const DockLayout&);` `std::optional<DockLayout> parseDockLayout(std::string_view text, std::vector<DockParseError>* errors = nullptr);` (warnings do not fail it; ids assigned, normalised)
  - `void normalizeDock(DockLayout&);` `const DockNode* findDockNode(const DockLayout&, DockNodeId);`
  - `struct DockLocation { int floatIndex = -1; DockNodeId stack = 0; std::size_t index = 0; };` (`floatIndex` -1: the main tree) `std::optional<DockLocation> findDockPanel(const DockLayout&, std::string_view id);`
  - `bool removeDockPanel(DockLayout&, std::string_view id);` `bool dockPanelAt(DockLayout&, std::string_view id, DockNodeId target, DockSide side, std::size_t tabIndex = static_cast<std::size_t>(-1), float fraction = 0.5f);` (an id not yet in the layout is added; a `closed` entry is taken off) `bool floatDockPanel(DockLayout&, std::string_view id, Rect rect, bool osWindow = false);` `bool dockFloatAt(DockLayout&, std::size_t floatIndex, DockNodeId target, DockSide side, float fraction = 0.5f);` (Center merges every panel of the float into the target stack in order). `bool dockPanelsAt(DockLayout&, std::span<const std::string> ids, DockNodeId target, DockSide side, std::size_t tabIndex = static_cast<std::size_t>(-1), float fraction = 0.5f, std::string_view current = {});` and `bool floatDockPanels(DockLayout&, std::span<const std::string> ids, Rect rect, bool osWindow = false, std::string_view current = {});` move several panels atomically into one stack, in order, `current` (else the first id) current: whole-stack drags and floats (P12); `dockPanelAt` and `floatDockPanel` forward to them. `inline constexpr int kMaxDockDepth = 64;` (parser and operations; P13). All per Decisions "Placement semantics" and "Normalisation"; a false return leaves the layout unchanged.
- Produces (number_detail.hpp): `namespace wb::detail { std::optional<float> decimalToFloat(bool negative, std::string_view intDigits, std::string_view fracDigits, int extraScale); }` and its tables, moved unchanged.

- [ ] **Step 1: Write the failing tests** (`test_dock_layout.cpp`):
  - "serialize and parse round-trip a nested layout": a main split (horizontal 0.2/0.6/0.2) with a vertical split inside, a float and a closed panel: `serialize(parse(serialize(L))) == serialize(L)`, and the text equals this golden:
    ```
    dock 1
    main
      split horizontal 0.2000 0.6000 0.2000
        tabs current=hierarchy
          panel hierarchy
        split vertical 0.7000 0.3000
          tabs current=scene
            panel scene
            panel game
          tabs current=console
            panel console
        tabs current=inspector
          panel inspector
    float x=820 y=120 w=360 h=480
      tabs current=profiler
        panel profiler
    closed animator
    ```
  - "parse accepts quoted ids with escapes and ignores unknown keys": `panel "my \"odd\" id" color=red` → id `my "odd" id`; serialised back quoted.
  - "parse reports errors with line numbers and returns nullopt": a weight `0.x` on line 3 and a `panel` outside `tabs` on line 6: two errors, lines 3 and 6.
  - "an unknown keyword skips its block with a warning and a newer version parses with a warning".
  - "nesting deeper than 64 levels is refused".
  - "normalize drops empty stacks, collapses single-child splits and flattens same-orientation splits": `[0.5, split horizontal [0.5, 0.5]]` inside a horizontal split becomes three children weighted 0.5/0.25/0.25.
  - "normalize repairs weights and current and drops duplicate ids": weights `{NaN, -1, 2}` become `{2, 2, 2}` (the mean of the valid ones), so each is 1/3; a `current` not in the stack becomes its first panel; a duplicate id in a float is dropped.
  - "dockPanelAt splits a stack and inserts beside a same-orientation sibling": Right of the scene stack at 0.5 inside the vertical split wraps it in a horizontal split 0.5/0.5; Top of that new split node (a split target; P15) then inserts a sibling before it in the vertical split, taking half of its weight.
  - "dockPanelAt at the root wraps the area"; "dockPanelAt Center inserts at the tab index and makes it current".
  - "dockPanelAt into its own single-panel stack is refused and changes nothing".
  - "dockPanelsAt and floatDockPanels move a whole stack keeping order and current" (P12).
  - "an operation nesting deeper than kMaxDockDepth is refused" (P13).
  - "a closed panel's state is written on its closed line and parsed back" (`closed animator state="x y"`; P14).
  - "removing the last panel of a split collapses it".
  - "floatDockPanel and dockFloatAt move panels out and back": Center merges two float panels into a stack in order; the empty float goes.
  - "weights are written with four decimals and rects as integers" (0.33333 → `0.3333`; x 10.6 → `11`).
  - "parse of a 5000-panel layout keeps every panel once" (counted: `findDockPanel` finds each, the serialised text has 5000 `panel` lines).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `widgetbox/dock_layout.hpp`.
- [ ] **Step 3: Implement** as specified (move `decimalToFloat` first and confirm `*test_theme_parse.cpp` still passes).
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_dock_layout.cpp,*test_theme_parse.cpp,*test_theme_file.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_dock_layout.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): the dock layout model, its operations and a human-readable text format`

---

### Task 6: DockPanel, DockStack, DockArea and DockSpace

**Files:**
- Create: `include/widgetbox/dock.hpp`, `src/core/dock_space.cpp`, `tests/core/test_dock_space.cpp`
- Modify: `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Task 5 (the model and operations), Task 4 (`TabView`, `TabBar`, `TabInfo`), Task 2 (`Splitter`), Task 1 (`childDetached`), `Widget::moveTo`, `focusWithinChanged`, `requestAfterLayout`.
- Produces (dock.hpp):
  - `struct DockPlacement { std::string relativeTo{}; DockSide side = DockSide::Center; float fraction = 0.25f; };` (empty `relativeTo`: Center → the active stack, else the first; a side → the main area's edge)
  - `class DockPanel : public BoxLayout` (vertical): `DockPanel(std::string id, std::string title);` `const std::string& id() const`, `DockPanel& setTitle(std::string)`, `const std::string& title() const`, `DockPanel& setIcon(std::optional<Icon>)`, `const std::optional<Icon>& icon() const`, `DockPanel& setClosable(bool)`, `bool closable() const`, `DockPanel& setFloatable(bool)`, `bool floatable() const`, `DockPanel& setDetachable(bool)`, `bool detachable() const`, `DockPanel& setCanClose(std::function<bool()>)`, `DockPanel& setStateSaver(std::function<std::string()> save, std::function<void(std::string_view)> restore)`, `DockSpace* dockSpace() const`, `bool isOpen() const`, `bool isFloating() const`, `void activate()` (current tab, focuses the first focusable descendant unless focus is already inside, raises its frame), `bool close()`; `Signal<> closed, opened;` with `onClosed`, `onOpened`; `setTooltip` re-declared. typeName `"DockPanel"`, `Role::DockPanel`. A title or icon change updates its tab.
  - `class DockStack : public TabView`: typeName `"DockStack"`, `Role::DockStack`, `styleParts()` `{"empty"}` (the empty main area's text, "Drop panels here"); `DockPanel* currentPanel() const`, `DockNodeId node() const`; re-declares TabView's helpers and setters.
  - `class DockArea : public Widget`: typeName `"DockArea"`, `Role::DockArea`; `DockSpace* space() const`, `bool isFloating() const`, `std::vector<DockStack*> stacks() const`, `DockStack* stackAt(Vec2 windowPoint) const`, `DockStack* stackOf(DockNodeId) const`. Children: the top node's widget (the DockSpace also has its hidden parking child). `space()` is a stored pointer the DockSpace sets, not an ancestor walk (P18).
  - `class DockSpace : public DockArea`: `DockSpace();` `template <class T = DockPanel, class... A> T& addPanel(std::string id, std::string title, DockPlacement where = {}, A&&... args)` (constructs `T(id, title, args...)`; throws `std::logic_error` for an id already registered), `DockPanel* panel(std::string_view id) const`, `std::vector<DockPanel*> panels() const`, `bool dockPanel(DockPanel& p, DockPanel& relativeTo, DockSide side, float fraction = 0.5f)`, `bool dockPanelAtEdge(DockPanel& p, DockSide side, float fraction = 0.25f)`, `bool closePanel(DockPanel&)`, `bool showPanel(DockPanel&)`, `void forgetPanel(std::string_view id)`, `DockSpace& setMaximized(DockPanel*)`, `DockPanel* maximized() const`, `DockPanel* activePanel() const`, `const DockLayout& dockLayout() const`; `Signal<> layoutChanged; Signal<DockPanel*> activePanelChanged;` with `onLayoutChanged`, `onActivePanelChanged` (both from `afterLayout()` or handlers; `layoutChanged` at most once per update); `setTooltip` re-declared. typeName `"DockSpace"`. Removing the DockSpace removes its panels, its frames and its drop overlay (they live in the window's overlay: removed by its destructor, moved by `windowChanged`; P18). The reconcile ignores `childDetached` (P17) and the `sizesChanged` of its own `setSizes` (P16).
- Built-in rules (and widgets.wbtheme, triples `{"DockArea", "", ""}`, `{"DockStack", "", ""}`, `{"DockStack", "", "empty"}`, `{"DockPanel", "", ""}`): `DockArea {background background}`; `DockStack {background surface, border border, borderWidth 1}`; `DockStack::empty {foreground textMuted}`; `DockPanel {background transparent}`.

- [ ] **Step 1: Write the failing tests** (`test_dock_space.cpp`; window 1000x700, a DockSpace filling the root, MonoTestFont):
  - "addPanel docks into one stack by default and the first panel is current".
  - "addPanel with a side splits relative to another panel": inspector `{"scene", Right, 0.25}`: a `Splitter` tagged `dock` with two stacks; the inspector stack's width is 0.25 of the room after the handle, within 0.5.
  - "dockPanel moves a panel between stacks and keeps its widget": same address and children; the emptied stack is gone and the split collapsed (`stacks().size() == 1`).
  - "a focused widget inside a re-docked panel keeps focus and the panel stays active": `activePanelChanged` not emitted by the move, `hasFocus()` true after `update(0)`.
  - "closePanel parks the panel hidden and showPanel puts it back where it was" (same stack node and index; `closed` then `opened`).
  - "setCanClose false keeps the panel open".
  - "setMaximized shows only that panel's stack and restore brings the splitter sizes back" (`sizes()` equal within 0.5).
  - "dragging a dock splitter updates the weights and emits layoutChanged once".
  - "a window too small for the minimums keeps the saved weights" (shrink below the minimums and back: `dockLayout()` weights unchanged, no `layoutChanged`; P16).
  - "moving a panel to a non-dock parent unregisters it" (`panel(id) == nullptr`, the id gone from the layout; P17).
  - "a stack's minimum is its panels' largest minimum plus the tab bar".
  - "a window narrower than the stacks' minimums gives each its minimum scaled down" (no negative size).
  - "removing a panel widget drops it from the layout".
  - "a docking change reuses the untouched stacks and splitters" (counted: the other stacks' and splitters' addresses unchanged, no `destroyed` among them).
  - "an empty DockSpace shows its empty stack".
  - "removing the DockSpace from a layoutChanged handler is safe" (ASan; CHECK the parent has no children after `update(0)`).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `widgetbox/dock.hpp`.
- [ ] **Step 3: Implement** as specified (the reconcile walks the pruned model, reuses widgets by node id, moves panels with `moveTo` at their tab index, then removes dead node widgets), plus the rules in all three places.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_dock_space.cpp,*test_tab_bar.cpp,*test_splitter.cpp,*test_theme_file_examples.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_dock_space.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): DockSpace, DockArea, DockStack and DockPanel built from the dock layout model`

---

### Task 7: Drag to dock: zones, markers and the preview

**Files:**
- Create: `src/core/dock_drag.cpp`, `src/core/dock_detail.hpp` (`DockDropOverlay`), `tests/core/test_dock_drag.cpp`
- Modify: `include/widgetbox/dock.hpp`, `src/core/dock_space.cpp`, `include/widgetbox/drag_drop.hpp`, `src/core/drag_drop.cpp` (`DragResult::cancelled`, `pos`), `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`, `CMakeLists.txt`
- Test: `tests/core/test_drag_drop.cpp`

**Interfaces:**
- Consumes: Task 6, Task 4 (`TabBar::dragStarting`, `setDragOutEnabled`, `setInsertIndicator`, `insertionIndexAt`), Task 5 (`dockPanelAt`, `dockPanelsAt` for whole stacks), 2b-2 (`Widget::dragOver`/`dragLeave`/`drop`, `startDrag`, `DragEvent`, `DragOptions::finished`).
- Produces (drag_drop.hpp): `DragResult` gains `bool cancelled = false;` and `Vec2 pos{};` (Decisions: always set, in `window`'s units, else the origin window's; P22).
- Produces (dock.hpp):
  - `inline constexpr std::string_view kDockPanelFormat = "widgetbox/dock-panels";` `struct DockDragData { const DockSpace* space = nullptr; std::vector<std::string> panels; bool wholeStack = false; };` (`space` is an identity, never dereferenced)
  - `struct DockDropSpot { DockNodeId target = 0; DockSide side = DockSide::Center; std::size_t tabIndex = static_cast<std::size_t>(-1); float fraction = 0.5f; bool areaEdge = false; bool marker = false; Rect preview; };`
  - `DockArea`: `std::optional<DockDropSpot> dropSpotAt(Vec2 windowPoint, const DockDragData&, PointerType type = PointerType::Mouse) const` (no user code; nullopt when refused); overrides `dragOver`, `dragLeave`, `drop` (accepting `kDockPanelFormat` of its own DockSpace as Move). `DockSpace` constants `kEdgeZone = 16, kSideZone = 0.25f, kSplitFraction = 0.5f, kEdgeFraction = 0.25f, kMarkerSize = 32, kTouchMarkerSize = 44, kMarkerGap = 8` (static constexpr).
  - `DockStack` enables its bar's drag-out and fills `DockDragData` (one panel; or the whole stack from the empty strip), label the title, icon the panel's.
  - `DockDropOverlay` (internal, `src/core/dock_detail.hpp`, which tests include through P1's include path; typeName `"DockDropOverlay"`, never hit-test visible, `styleParts()` `{"preview", "marker", "markerHot"}`), in the window's overlay while a dock drag targets an area of that window, with the lifetime and order of Decisions (P21).
- Built-in rules (and widgets.wbtheme, triples `{"DockDropOverlay", "", "preview"}`, `{"DockDropOverlay", "", "marker"}`, `{"DockDropOverlay", "", "markerHot"}`): `::preview {background alpha(primary, 0x33), border primary, borderWidth 2, radius radiusSm}`; `::marker {background surfaceRaised, foreground textMuted, border border, borderWidth 1, radius radiusSm, shadow elevation1}`; `::markerHot {background primary, foreground onPrimary, border primary, borderWidth 1, radius radiusSm}`.

- [ ] **Step 1: Write the failing tests:**
  - test_drag_drop.cpp: "finished reports cancelled for Escape and the window point for a release over nothing": Escape → `cancelled`, release over nothing at (300, 40) → `!cancelled`, `pos == {300, 40}`, `window == &win`; a release outside the window at (-50, 40) (FakePlatform without positions) → `window == nullptr`, `pos == {-50, 40}` in the origin window's units (P22).
  - `test_dock_drag.cpp` (window 1000x700; scene | inspector (Right 0.25), console below scene (Bottom 0.3)):
    - "dragging a tab out of its bar starts a dock drag carrying the panel id" (`DockDragData::panels == {"console"}`, `wholeStack` false).
    - "dropping on the centre of a stack tabs the panel there" (console into the scene stack, current, the console stack gone).
    - "dropping on a stack's side zones splits it" (four subcases; console leaves first, so the root is horizontal scene 0.75 / inspector 0.25: Left and Right of scene insert a sibling, the two halves 0.375/0.375 beside inspector 0.25; Top and Bottom wrap scene in a vertical split 0.5/0.5; P19).
    - "dropping on the tab bar inserts at the pointer's index" (between scene's two tabs: index 1; the insert caret shown while over it).
    - "the area edge docks across the whole area" (8 units from the left edge: a root split with the panel's weight 0.25).
    - "a marker under the pointer wins over the zone" (the Left marker inside the centre zone docks Left).
    - "the preview shows where the panel will land and goes when the drag ends": the overlay's preview rect equals `dropSpotAt(...)->preview`; no `DockDropOverlay` in the overlay after the drop.
    - "dropping a stack's only panel onto its own stack is refused" (`NotAllowed`, no preview, layout unchanged).
    - "Center on its own multi-panel stack's content is refused but its tab bar reorders" (P20).
    - "moving a dock drag from one area to another keeps one drop overlay" (a frame's area and the main one: the same `DockDropOverlay` address, after the frames in the overlay; P21).
    - "dragging a stack's empty tab-strip area drags the whole stack" (panels and current kept, in order).
    - "Escape cancels a dock drag and leaves the layout unchanged" (serialised text equal).
    - "a drag from another DockSpace is refused".
    - "a touch long press on a tab docks it and the markers are touch-sized" (marker rects 44 wide).
    - "removing the dragged panel during a dock drag cancels it safely" (ASan; CHECK no overlay left, the panel absent from the layout).
    - "a dock drag creates and destroys no widgets after its first Move" (counted with `destroyed` connections and the overlay's child count over 20 Moves).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `DragResult::cancelled`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_dock_drag.cpp,*test_drag_drop.cpp,*test_item_view_drag.cpp,*test_theme_file_examples.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_dock_drag.cpp,*test_drag_drop.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): drag tabs to dock with zones, markers and a live preview; DragResult reports cancel and position`

---

### Task 8: Floating frames, dock back and the tab menu

**Files:**
- Create: `src/core/dock_frame.cpp`, `tests/core/test_dock_float.cpp`
- Modify: `include/widgetbox/dock.hpp`, `src/core/dock_space.cpp`, `src/core/dock_drag.cpp`, `src/core/dock_detail.hpp` and `src/core/input.cpp` (the raise-on-press hook; P24), `include/widgetbox/backend.hpp` (`Cursor::ResizeNWSE`, `ResizeNESW`), `src/sdl3/platform.cpp` (`SDL_SYSTEM_CURSOR_NWSE_RESIZE`, `_NESW_RESIZE` in `systemCursor`), `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Tasks 5-7 (`floatDockPanel`, `floatDockPanels`, `dockFloatAt`, `DragResult::cancelled`/`pos`, `dropSpotAt`), `Window::overlay()`, `Window::contentRect()`, `Menu`, `Widget::setContextMenu`.
- Produces (backend.hpp): `PlatformBackend::Cursor` appends `ResizeNWSE, ResizeNESW` (release note: exhaustive switches on `Cursor` must handle them).
- Produces (dock.hpp):
  - `class DockFrame : public Widget`: typeName `"DockFrame"`, `Role::DockFrame`; `DockArea& area()`, `Rect frameRect() const`, `DockFrame& setFrameRect(Rect)` (window layout units, clamped per Decisions; placed as a Canvas child of the overlay, the shrink clamp from `afterLayout()`; P23); `static constexpr float kResizeZone = 6, kTouchResizeZone = 12, kKeepVisible = 32;` `static constexpr Size kDefaultSize{320, 240};` `static constexpr Vec2 kGrabOffset{20, 12};`; `cursor()` per edge and corner.
  - `DockSpace`: `bool floatPanel(DockPanel&, Rect windowRect)`, `bool dockBack(DockPanel&)`, `std::vector<DockFrame*> frames() const`, `DockSpace& setTabMenuBuilder(std::function<void(Menu&, DockPanel&)>)`, `DockSpace& setFloatingAllowed(bool)` (default true; false: a release over no target changes nothing).
  - The built-in tab menu per Decisions; its items: "Maximize" / "Restore", "Float", "Dock Back", "Close".
- Built-in rules (and widgets.wbtheme, triple `{"DockFrame", "", ""}`): `DockFrame {background surface, border border, borderWidth 1, radius radiusMd, shadow elevation2}`.

- [ ] **Step 1: Write the failing tests** (`test_dock_float.cpp`; window 1000x700):
  - "releasing a dock drag over no target floats the panel in a frame at the release point": the root is a Column of a 40-unit Label header and the DockSpace; released on the header at (500, 10): a `DockFrame` first among the overlay's children, `frameRect()` top-left (480, 0) after clamping (y -2 → 0), size 320x240; `isFloating()`; `layoutChanged` once.
  - "a non-floatable panel released over no target stays where it was".
  - "dragging a frame's tab strip moves the frame and keeps it reachable" (dragged to (-900, -900): 32 units of its strip remain inside the window).
  - "frame edges and corners resize it within its minimum" (the bottom-right corner shows `ResizeNWSE`; resized below the content minimum stops there).
  - "a touch drag on a frame edge resizes it" (12-unit zone).
  - "a press on a frame raises it above the other frames but below popups" (an open Popup stays last; a press on a Button inside the lower frame, which consumes the Down, raises it too; P24).
  - "Escape during a frame move or resize restores its rect" (P10).
  - "a frame's stack strip moves the frame and the main area's strip drags the stack" (P25).
  - "a tab dragged from a frame docks into the main area and the empty frame goes".
  - "dropping a frame's strip on a marker docks the whole frame and a plain move docks nothing".
  - "the window shrinking keeps frames reachable".
  - "floating and docking back keep focus" (a focused TextField inside; `dockBack` returns it to its old stack and index).
  - "the tab menu offers Maximize, Float, Dock Back and Close": item texts in order; Dock Back disabled for a docked panel; Close disabled for a non-closable one; `setTabMenuBuilder` replaces them.
  - "closing the last panel of a frame removes the frame" and "closing the last panel of a frame while moving it is safe" (ASan).
  - "removing a frame's panel from its closed handler is safe" (ASan; CHECK no frame left).
  - "with OS windows unavailable a detachable panel still floats in-window" (FakePlatform `multi = false`).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `DockFrame`.
- [ ] **Step 3: Implement** as specified, plus the rule in all three places and the SDL cursor mapping.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_dock_float.cpp,*test_dock_drag.cpp,*test_dock_space.cpp,*test_theme_file_examples.cpp"`, the whole suite, `cmake --build build-clang` (exit 0) and `ctest --test-dir build-clang -R sdl3`, `build-text-asan/tests/widgetbox_core_tests -sf="*test_dock_float.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): floating dock frames in a window, dock back and the tab context menu`

---

### Task 9: Saving and restoring layouts

**Files:**
- Create: `tests/core/test_dock_persist.cpp`
- Modify: `include/widgetbox/dock.hpp`, `src/core/dock_space.cpp`

**Interfaces:**
- Consumes: Task 5 (`serializeDockLayout`, `parseDockLayout`, `DockParseError`), Tasks 6-8.
- Produces (dock.hpp, `DockSpace`): `std::string saveLayout() const` (the model with placeholders, frame rects and each live panel's saver output as `state=`); `bool restoreLayout(std::string_view text, std::vector<DockParseError>* errors = nullptr)` (parse; on failure nothing changes; on success: node ids carried over from the live layout per Decisions "Node ids" (P26), panels the text names are placed, unknown ids become placeholders, registered panels it does not name are closed, frames are rebuilt clamped into the window, each panel's restorer gets its state string (closed panels' too; P14), the maximised stack applies, `os` floats become frames keeping `osWindow` and `desktopPos` for the next save (P27); `layoutChanged` once); `DockSpace& setDefaultPlacement(std::string_view id, DockPlacement)` (also recorded by `addPanel`; used by `showPanel` when no place is remembered).

- [ ] **Step 1: Write the failing tests** (`test_dock_persist.cpp`):
  - "saveLayout writes the documented format": the Task 5 golden layout built through `addPanel` and `dockPanel`, frame at (820, 120, 360, 480): `saveLayout()` equals the golden text.
  - "restoreLayout rebuilds splits, tabs, current, frames and weights": restore into a fresh DockSpace with the same panels; `saveLayout()` equals the input.
  - "an unknown panel id is kept as a placeholder and a later addPanel lands there".
  - "panels the layout does not name are closed and showPanel brings them back at their default placement".
  - "a malformed layout is refused with line numbers and leaves the current layout".
  - "panel state strings round-trip through the saver and restorer" (quotes and a newline in the state).
  - "a layout saved in a larger window restores frames clamped into a smaller one".
  - "restore keeps focus on a still-shown panel's focused widget".
  - "restoring the same layout again reuses every stack, splitter and frame" (counted: addresses unchanged, no `destroyed`; possible through the id carry-over, P26).
  - "an os float restores as a frame and saves back with os and desktop kept" (`float x=820 y=120 w=360 h=480 os desktop=2100,200` round-trips through `restoreLayout`, a frame move to (700, 100) and `saveLayout`: `float x=700 y=100 w=360 h=480 os desktop=2100,200`; P27, the 2c-2 hand-off).
  - "a closed panel's state survives save and restore" (P14).
  - "restoring from a layoutChanged handler is safe" (ASan; the second restore wins; CHECK the final text).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `DockSpace::saveLayout`.
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_dock_persist.cpp,*test_dock_layout.cpp,*test_dock_space.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_dock_persist.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): save and restore dock layouts as text, keeping unknown panels as placeholders`

---

### Task 10: The docked editor shell, docs, dispositions, CI

**Files:**
- Modify: `examples/editor_shell/main.cpp`, `examples/CMakeLists.txt` (the example's comment), `README.md`, `docs/guides/theming.md`, `docs/superpowers/notes/2026-10-21-layer1a-followups.md`

**Interfaces:**
- Consumes: everything above; no new library API (a missing one is a gap in an earlier task: fix it there).
- The example: the three fixed splitter panels become a `DockSpace` with Unity's default panels (Hierarchy with a TreeView, Scene, Game, Inspector, Console, Project), Hierarchy and Inspector closable, Scene not; the menu bar gains a Window menu (a checkable item per panel: show or close it) and View gains Save Layout, Load Layout and Reset Layout (Save and Load use `SDL_GetPrefPath("WidgetBox", "editor_shell")` + `layout.wbdock` through `SDL_SaveFile`/`SDL_LoadFile`, skipped under the smoke run, which keeps the text in memory); the Toolbar sits in a narrow panel so its overflow shows. 2a's checks stay.
- The smoke run (`WIDGETBOX_APP_SMOKE_ITERATIONS=3`) adds queued real input: drag the Console tab onto the Scene stack's centre (now tabbed there), drag Inspector onto the Project stack's left zone (split), drag a dock splitter handle (weights change), drag Game out over the menu bar (floats in a frame), drag the frame's strip (moves), drag Game's tab back onto the Scene stack's bar (re-docked, the frame gone), double-click a tab (maximised) and again (restored), Escape mid-drag (layout unchanged), Save Layout, Reset Layout, Load Layout (the saved text equals `saveLayout()`), the toolbar overflow menu opened with the keyboard triggers a command.

- [ ] **Step 1: Extend the example and its smoke checks.** `cmake --build build-clang` (exit 0); `ctest --test-dir build-clang -R example_editor_shell` fails until they pass.
- [ ] **Step 2: Implement** them.
- [ ] **Step 3: Update the docs and the notes.** README: the Layer 2c-1 widgets and services, the layout format summary, and release notes (`DragResult` gained `cancelled` and `pos`; `Cursor` gained `ResizeNWSE`, `ResizeNESW`; `Role` gained six roles; `Widget::childDetached`; the capturer owns the cursor). theming.md section 2's parts table: TabBar (`tab`, `close`, `indicator`, `overflow`, `insert`, tag `active`), TabView, DockArea, DockStack (`empty`), DockPanel, DockFrame, DockDropOverlay (`preview`, `marker`, `markerHot`), ToolbarOverflow, `Splitter::handle:focus`, `Splitter.dock`. Notes: in the dispositions table update in place the 2c rows (press-drag-release menus, toolbar overflow, splitter keyboard, native popup windows ruling, the `widgetbox::editor` row with the packaging ruling) and mark done in place, with the task, the "From Layer 2a" cursor, overflow, fade-out and hoverWithin items and the two "(2c)" 2a-2 residuals and the `routedKey` nit (Task 1); record that the TreeModel membership query and TreeView's incremental index were not needed by docking (→ 2d); add a "From Layer 2c-1" section for anything new. Duplicate no row.
- [ ] **Step 4: Verify.** `grep -nE '(->|\.)(measure|arrange)\(' src/core/*.cpp`: the new containers appear only through the cached forms. Then, each after its `cmake --build` exits 0: `ctest --test-dir build --output-on-failure`, `ctest --test-dir build-clang`, `ctest --test-dir build-text-asan`, `ctest --test-dir build-asan-sdl3`, `cmake -DJOB=default -P tools/ci/run.cmake`, `cmake -DJOB=tsan -P tools/ci/run.cmake`, `cmake -DJOB=android -P tools/ci/run.cmake` (the mobile smoke still passes; the only device step).
- [ ] **Step 5: Commit.** `feat(examples): a docked editor shell; docs and dispositions for Layer 2c-1`

---

## Disposition (2c-1 scope and notes items)

| Item | Where |
|---|---|
| Dock spaces, tab stacks, splits, drop targets (design §6 "2c") | 2c-1 Tasks 4-7 |
| Re-ordering tabs; dragging to split and tab; previews | 2c-1 Tasks 4, 7 |
| Floating (in-window), dock back | 2c-1 Task 8 |
| Layouts saved and loaded as text, surviving unknown ids (design §6) | 2c-1 Tasks 5, 9 |
| Tear-off into OS windows, re-docking across windows, platform capabilities, Wayland mode | 2c-2 |
| Captured-drag cursor (notes, From Layer 2a) | 2c-1 Task 1 |
| hoverWithinChanged after a same-window moveTo (notes, From Layer 2a) | 2c-1 Task 1 |
| An aborted cross-window moveTo leaves a rejected Dialog visible (2a-2 re-review) | 2c-1 Task 1 |
| test_menu_bar.cpp hand-declares `routedKey` (2a-2 re-review) | 2c-1 Task 1 |
| Splitter keyboard resizing; drag or setSizes while a stretch pane is hidden; handle fade-out | 2c-1 Task 2 |
| Toolbar overflow menu | 2c-1 Task 3 |
| Press-drag-release menus (2a-2 out of scope) | 2c-1 Task 3 |
| Native popup windows (revisit in 2c) | Ruled: still no (Decisions) |
| `widgetbox::editor` (decide at the 2c/2d preflight) | Ruled: docking in core; the target stays reserved for 2d (Decisions) |
| Tree drag keys and a TreeModel membership query; TreeView incremental row index | Not needed by docking; stay open for 2d |
| Borderless OS preview window outside every window (2b-2) | 2c-2 |
| Re-dock on Wayland (2b-2 accepted limit) | 2c-2 |
| `windowAt` overlapping windows; multi-display drags and restore | 2c-2 |

---

## Revision log

Preflight rulings (`.superpowers/sdd/2026-10-25-layer2c-docking/preflight.md`) and final-review fixes are recorded here as they are applied, in the 2b plans' form ("P1: what changed (where)").

- P1: core tests get `src/core` as a private include directory; test_menu_bar includes `menu_detail.hpp`, Task 7's checks `dock_detail.hpp` (Task 1 Files, Task 7 Interfaces).
- P2: the aborted-move dialog test removes `newParent` from `finished`; only dialogs still closed are hidden, a re-opened one stays (Task 1).
- P3: Task 1 owns splitter.hpp's cursor sentence, Task 2 only the keyboard and fade-out ones (Tasks 1, 2).
- P4: a handle press never takes focus; keyboard focus through `focusHandle` or a Tab stop; first splitter test reworded, a keep-focus case added (Decisions "Splitter keyboard", Task 2).
- P5: toolbar overflow: items that do not fit are arranged at an empty rect, the button is created, moved and shown only from `afterLayout()`, a square of the line's cross size; test checks `visibleBounds()` with the width arithmetic (Decisions "Toolbar overflow", Task 3).
- P6: Toolbar's and TabBar's overflow Menus follow the Dropdown lifetime pattern; a TabBar removal case added (Decisions, Tasks 3, 4).
- P7: press-drag-release hands the press's capture to the opened Menu (old capturer gets Cancel); input.cpp and menu_detail.hpp are required Files (Decisions, Task 3).
- P8: tab cycling is physical Ctrl on every platform (Cmd+Tab is the macOS app switcher); close stays Primary+W (Decisions "Stacks", Task 4).
- P9: the tab overflow menu has no check mark (action items have no check state) (Task 4).
- P10: Escape cancels a tab reorder, a frame move and a frame resize through `cancelPointerGesture` (Decisions, Tasks 4, 8).
- P11: dropped `TabBar.active::tab:checked` and its triple (it repeated `TabBar::tab:checked`) (Task 4).
- P12: `dockPanelsAt` and `floatDockPanels` move whole stacks atomically, keeping order and current (Task 5; consumed by Tasks 7, 8 and 2c-2).
- P13: `kMaxDockDepth` 64 bounds the parser and the operations, so every saved layout parses (Decisions, Task 5).
- P14: `closed <id> [state=...]` keeps a closed panel's state (Decisions text format, Tasks 5, 9).
- P15: the side rules apply to any target node, Center only to stacks; Task 5's "Top of it" reads as the split node (Decisions, Task 5).
- P16: the DockSpace ignores the `sizesChanged` of its own `setSizes`; no `layoutChanged` for changes under 1e-4; a small-window case added (Decisions "Splits", Task 6).
- P17: the reconcile ignores `childDetached`; user removal via `destroyed`; a user `moveTo` out of the dock unregisters (Decisions "Panels", Task 6).
- P18: `DockArea::space()` is a stored pointer; the DockSpace removes and moves its frames and drop overlay (Decisions "Ownership", Task 6).
- P19: the side-zone test expects sibling insertion (0.375/0.375 beside 0.25) for Left/Right and a 0.5/0.5 wrap for Top/Bottom (Task 7).
- P20: Center on the panel's own multi-panel stack's content is refused (Decisions "Drop targets", Task 7).
- P21: one drop overlay per window per drag, emptied while no area of the window accepts, removed at the end of the drag (an internal end-of-drag hook) from its own `afterLayout()`; overlay order frames, drop overlay, the rest (Decisions, Task 7; revised by the Task 7 review).
- P22: `DragResult::pos` is always set (the origin window's units when `window` is null); a test case added (Decisions "Drag result", Task 7).
- P23: a DockFrame is a Canvas child of the overlay; the shrink clamp runs from `afterLayout()` (Decisions "Floating", Task 8).
- P24: a press in a frame raises it through an internal hook in input.cpp's Down path (Decisions, Task 8 Files and test).
- P25: inside a frame the stack strip moves the frame; in the main area it drags the stack; Float from the menu uses the stack's rect (Decisions, Task 8).
- P26: `restoreLayout` carries node ids over (stacks by first panel, splits by path and orientation, floats by first panel), so a repeat restore reuses widgets (Decisions "Node ids", Task 9).
- P27: `os` floats keep `osWindow` and `desktopPos` through restore-as-frame and save; a Task 9 case added (2c-2 hand-off).
- P28: 2c-2 aligned: float `x, y` in the main window's layout units, `floatDockPanels`, P22's `pos`, P18's `space()` (2c-2 plan, its Revision log).
- P29: final review I1: docking panels anywhere but the maximised panel's stack (a drop, a frame docked on a marker, `dockPanel`, `dockPanelAtEdge`, `dockBack`, `showPanel`, a new panel's placement) clears `maximized` first, so they show; a drop into that stack keeps it (dock_space.cpp `unmaximizeFor`, dock.hpp DockSpace and DockArea comments, test_dock_drag.cpp, test_dock_float.cpp).
- P30: final review I2: `DockFrame::captureDropped` ends a move or resize without user code (the move overlay released and removed at its afterLayout, cursor reset) and requests afterLayout, so the clamp and the layout record run (dock_frame.cpp, `DockDropOverlay::releaseMover`, test_dock_float.cpp).
- P31: final review M1: when a rebuild parks the panel holding focus, focus moves into the current panel of the stack it left, else the maximised panel, else the active stack's; the active stack falls back to the maximised panel's, else the first shown stack, so `activePanel()` is not null while a panel shows (dock_space.cpp reconcile steps 6 and 7, test_dock_space.cpp).
- P32: final review M2: `DockArea::setTooltip` returns `DockArea&` (dock.hpp; test_dock_space.cpp).
- P33: final review M3: a TabView whose bar was removed or moved returns a hidden, empty spare TabBar from `bar()` (tab_bar.hpp, tab_view.cpp; test_tab_bar.cpp, test_dock_space.cpp).
- P34: final review M4: the Menu press-handover behaviour change is in the README's 2c-1 release notes.
- P35: final review M5 and Task 10 minors: new header lines wrapped to 100 columns (dock.hpp, dock_layout.hpp, tab_bar.hpp, splitter.hpp, toolbar.hpp, widget.hpp, backend.hpp); editor_shell main.cpp wrapped, its double clicks in a `doubleClickTab` helper, and a comment on the smoke's `trigger()`-driven commands and fixed coordinates.
- P36: final re-review N1: a TabView's bar slots (`currentChanged`, `tabMoved`) and a DockStack's (`dragStarting`, `closeRequested`, `tabDoubleClicked`, `currentChanged`, `tabMoved`) are `ScopedConnection`s dropped when the bar leaves (`childDetached`), and `reorderPage` does nothing without a bar, so a moved bar never reaches its old view (tab_view.cpp, dock_space.cpp; test_tab_bar.cpp, test_dock_space.cpp); the DockSpace header says showPanel ends a maximise only for a closed panel; Splitter's missing `setTooltip` re-declaration parked in the notes.
