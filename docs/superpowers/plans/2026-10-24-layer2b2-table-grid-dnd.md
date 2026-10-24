# WidgetBox Layer 2b-2: Table, Thumbnail Grid, Drag and Drop Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The rest of the data views and the drag-and-drop framework: a `TableView` with a sticky header and sortable, resizable, movable columns; a virtualized thumbnail `GridView` with marquee selection; one drag-and-drop framework for in-app drags (widgets, view items, between windows of the app) and files or text dropped in from the OS. The `data_views` example becomes an asset-browser composition built only from these blocks. First, the two structural follow-ups the 2b-1 final review left for this plan: a reorder primitive in `ItemView` and a move signal for tree models.

**Architecture:**
- **Reorders and moves:** `ItemView` learns "rows reordered, keys unchanged" (`itemsReordered`) and tracks the current row, the anchor and pending presses by key, so a sort or a tree move keeps the selection and current row. `TreeModel` gains `childMoved`, which TreeView splices without forgetting expansion or selection.
- **Table:** `TableView` is a container holding a `TableHeader` and a `TableBody` (an `ItemView`) as siblings, so the header never sits inside the clipping viewport (notes). Columns are descriptions (`TableColumn`), cells are drawn by the row or placed per-column delegate widgets. Sorting is a view-side permutation of model rows; keys stay model rows.
- **Grid:** `GridView` is an `ItemView` with 2D geometry (cells flowed into as many columns as fit), tile-laid `ViewItem`s and a marquee. `ScrollArea::autoScroll` serves the marquee and drags.
- **Drag and drop:** a Context-wide drag session takes over a pointer once a drag starts. Targets are asked innermost first through `Widget::dragOver` (or a `DropHandler` for composition). A preview follows the pointer in the overlay; Escape cancels. Item views are ready-made sources and targets with drop positions. Optional `PlatformBackend` capabilities let a drag cross into another window; OS drops arrive as `OsDropEvent`s and run the same session.

**Tech Stack:** C++26 mode (common subset), CMake 4.4, Ninja, doctest 2.4.12, SDL 3.4.18. Compilers: GCC 16.2, Clang 23, NDK r30.

**Spec:** `docs/superpowers/specs/2026-10-24-layer2-editor-kit-design.md` (§2 goals 5 and 6 "drag and drop", §6 "2b", §6 "Drag and drop", §6 "Platform capabilities", §8), under `docs/superpowers/specs/2026-10-21-widgetbox-design.md`. **Depends on** `2026-10-24-layer2b-list-tree.md` (2b-1), merged into main (6e9e5cf); its Decisions and Global Constraints apply here unchanged. Interfaces below are written against the merged 2b-1 headers (`item_view.hpp`, `list_view.hpp`, `tree_view.hpp`, `item_model.hpp`, `item_selection.hpp`, `scroll_area.hpp`, `widget.hpp`, `context.hpp`).

## Global Constraints

- Everything in 2b-1's Global Constraints, verbatim: the C++26 subset and the iOS 15 bans (no `std::filesystem`, `std::format`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `expected`), MIT and no new dependency, no OS calls in core (only `src/sdl3/` touches SDL), ASCII public headers (`\u` escapes in `.cpp`), `-Werror`, single-threaded UI with safe removal from any handler, doctest with no `;` in test names, layout units, counted (not timed) performance tests.
- **No enumerator named `None`** (X11 defines a `None` macro; `tests/core/test_hostile_macros.cpp`): 2b-1 uses `SelectionMode::NoSelection` and `ViewItem::Branch::Leaf`; this plan uses `SortOrder::Unsorted`, `DropAction::Ignore`, `ViewItem::Layout::Row`.
- **Android:** only through `cmake -DJOB=android -P tools/ci/run.cmake` or `tools/mobile/android_smoke.sh` (port 5580). Never a bare `adb`; never emulator-5554, emulator-5556 or device 3B15AB00E3K00000. Never push.
- **Theme rules:** each task that adds built-in rules adds them in the same task to `src/core/themes_builtin.cpp` (`addRules`), `examples/theme_switcher/themes/widgets.wbtheme` (same order) and `kBuiltinTriples` in `tests/core/test_theme_file_examples.cpp`. `highlight`, `selected` and `inactive` are 2b-1's (`alpha(primary, 0x33)`, `alpha(primary, 0x66)`, `alpha(textMuted, 0x33)`); `pressMix` as in `addRules`. Pooled items (rows, cells) have no `transitionSeconds` (2b-1 P13).
- **Layout rule:** new containers use `measureCached`/`arrangeCached`; `measure` and `arrange` run no user code (no model, comparator, delegate, handler or signal); rows are bound from `afterLayout()` or handlers (2b-1's second layout round shows them in the same update); signals are emitted from handlers or `afterLayout()`. `keyAt`, `indexOfKey`, `depthAt`, `itemBox`, `visibleRange` and `contentExtent` run no user code.
- **Fluent helpers:** every public `Signal` a new widget declares has an `onName` helper returning that class; subclasses re-declare inherited helpers and ItemView's setters (as `ListView` does: `setTooltip`, `onScrolled`, `setSelectionMode`, `setSelection`, `clearSelection`, `setRowHeight`, `setDelegate`, `scrollToIndex`, `setKeyboardScroll`, `setDirections`, `onSelectionChanged`, `onCurrentChanged(std::function<void(std::optional<ItemKey>)>)`, `onActivated`).
- **Target:** all of 2b-2 lives in `widgetbox::core`: the drag session is routed by core input (`input.cpp`, `focus.cpp`) and the views use core's uninstalled helpers. `widgetbox::editor` stays reserved for the 2c/2d preflight.
- Builds: `build` (GCC, SDL3 off), `build-clang` (Clang, SDL3, examples), `build-text-asan`, `build-asan-sdl3`. ctest's `-R` matches test-case names (doctest_discover_tests), not files, so each task runs its own files with `build/tests/widgetbox_core_tests -sf="*test_a.cpp"` and then the whole suite (P8). ASan runs use `build-text-asan/tests/widgetbox_core_tests -sf="*test_a.cpp"` (the `=` form; the space form silently filters nothing) or `ctest --test-dir build-text-asan -R widgetbox_core_all`. SDL tests are filtered with `-R sdl3`; their case names do not carry the `sdl3: ` prefix ctest adds.

## Review Focus

1. **A drag's source, target or window goes away mid-drag** (a drop handler removes the target, a `dropped` handler removes the dragged rows, the source view is destroyed, the window under the pointer closes). Nothing dangles, the preview goes, the cursor is restored, `finished` runs only for a live source. Tests: Task 5, "destroying the source during a drag is safe and finished is not called", "a drop handler that removes the target is safe"; Task 6, "removing the source view's rows in dropped is safe"; Task 7, "closing the window under a cross-window drag ends it safely".
2. **A drag that ends nowhere** (Escape, release over nothing, a refused drop, a pointer Cancel). The source learns `Ignore`, no stale preview or cursor. Tests: Task 5, "Escape cancels the drag and finished gets Ignore", "releasing over nothing finishes with Ignore", "the cursor shows NotAllowed over no target and is restored after the drop".
3. **The model changes while a table is sorted, or a tree item moves.** Rows land in sorted position and the selection, current row and expansion stay on the same data. Tests: Task 1, "itemsReordered keeps the selection and moves the current row with its key" and "a TreeStore move of a shown item keeps its expansion, selection and current row"; Task 3, "rows inserted while sorted land in sorted position" and "a sort keeps the selection and current on the same model rows".
4. **Columns wider than the window, or a window narrower than the minimums.** The body scrolls horizontally with the header in step; no column goes below its minimum or negative. Test: Task 2, "a table narrower than its columns scrolls horizontally and no column goes below its min width".
5. **Touch in views that both scroll and drag.** A quick swipe pans, a long press then move drags; a tap still selects. Tests: Task 5, "touch drags start after a long press and a quick swipe pans instead"; Task 6, "a touch long press on a row starts a drag of the selection".

---

## Decisions

- **Reorders (notes, 2b-1 final review I3).** 2b-1's `keysAreIndices()` tied two properties together. It is split: `keysShiftWithRows()` (a model insert or remove at view index i shifts the keys at and after i: lists, grids, an unsorted table) and `contiguousKeys()` (rows a..b have keys keyAt(a)..keyAt(b): the Shift-range fast path). A subclass whose keys move independently of view indices (a sorted table) books key shifts with the protected `shiftKeys(first, delta)` and then calls the protected `itemsReordered(newCount)`: the selection is kept (as `shiftKeys` left it), the current row, the anchor and the pending and touch presses are re-derived from their keys (ItemView records the key whenever it sets one of them; `keyAt` runs no user code), every bound item is marked stale and rebinds in the next `afterLayout()`, and `currentChanged` is emitted only if the current key changed (a key `shiftKeys` dropped moves the current row as a removal does: to the row now at its old index, clamped). `itemsReordered` costs O(bound items), never O(rows). A public `keyOfIndex(index)` lets hosts map view indices (a sorted table's drop index) to keys.
- **Tree moves (notes, 2b-1 final review I4).** `TreeModel` gains `Signal<ItemKey, std::size_t, ItemKey, std::size_t> childMoved` (old parent, old index, new parent, new index; the new index counted after the item left). `TreeStore::move` emits it once, after the move completed (no remove-then-insert pair, so no detached window for handlers; the old re-entrancy contract goes). TreeView handles it without forgetting: both places shown (the new parent shown and expanded) → the moved subtree's rows move in `rows_` and `itemsReordered(count())` re-derives current and anchor; only the old place shown → `itemsRemoved(first, n, {}, currentTo)` with an empty removed-keys span (expansion and selection kept; a current row inside moves to the new parent's nearest shown ancestor); only the new place shown → the subtree is read as for an insert (remembered expansion) and spliced in; neither → only branch arrows refresh. Both parents' arrows refresh in every case. Host models that still emit remove plus insert keep 2b-1's behaviour (documented).
- **Sticky header as a sibling** (notes: `childClipRect` clips all children alike). `TableView` is a plain container: `TableHeader` on top, `TableBody` (an `ItemView` scrolling both axes) below, both placed with `arrangeCached`. The header draws its sections itself (no widget per column), offset by the body's horizontal scroll; `TableBody::placeContent` (which runs on every offset change, `translatesOnScroll()` being false) invalidates the header's paint when the x offset changed (P6). The `TableView` forwards the common selection API; `body()` exposes the rest of `ItemView`.
- **Columns.** `TableColumn` describes title, width (default 120), min width (default 32), resizable, sortable, visible, alignment, the model column it shows, an optional comparator and an optional cell delegate. The columns vector order is the display order. With `setStretchLastColumn(true)` (default) the last visible column widens to fill the viewport; otherwise the content is the sum of the visible widths. Edge hit zone: 4 units each side of a section's right edge (12 for touch); dragging it resizes (clamped at the min width, `columnResized` at the end); a double click on it fits the column to its title and the materialised rows' cells. A press on a section and a horizontal move of more than 4 units drags the column; releasing moves it (`columnMoved`) (Task 3).
- **Cells.** A table row is a `ViewItem` (`"TableRow"`) with one `ViewItem::Cell` per visible column: text and icon drawn by the row (elided, aligned), or a widget made by the column's delegate (a child of the row, placed in the cell's box). Type-ahead and drag text read the first visible column.
- **Sorting.** A click on a sortable section sorts by it: a new column starts `Ascending`, then it alternates `Descending`/`Ascending`; `setSort(column, SortOrder::Unsorted)` restores model order. The view keeps a stable permutation of model rows and its inverse. Without a comparator it reads every row's text in that column once and orders it with `naturalLess` (ASCII case-insensitive; digit runs by numeric value, compared as strings: leading zeros stripped, longer run larger, then bytes, so no overflow; ties by bytes; a strict weak order). Sorting runs in the click handler, `setSort`, or the model signal handler (any model change under a sort books `shiftKeys` and re-sorts in full, O(n log n)); never in arrange; then `itemsReordered(count())`. Keys stay model rows, so the selection and current row follow their data, no `currentChanged` or `selectionChanged` is emitted by a sort, and the scroll offset is kept. `TableBody` returns true from `keysShiftWithRows()` and `contiguousKeys()` while unsorted (identity permutation), false while sorted.
- **Grid.** `GridView` flows cells (default 96x112, spacing 8, inside the view's padding) into `max(1, floor((width - padding.left - padding.right + spacing) / (cell.w + spacing)))` columns, row-major; keys are indices (both flags true). Tiles (`ViewItem::Layout::Tile`, set with the protected `ItemView::setItemLayout`): the icon fitted (Contain) in the top square, the text centred and elided below. Left/Right move by one, Up/Down by a row, PageUp/PageDown by the visible rows, Home/End. A change of the column count (a resize, `setCellSize`) keeps the first visible cell's row at the top, applied in `GridView::arrange` with `setArrangeOffset` (no user code). A mouse or pen press on empty space and a drag draws a marquee (part `marquee`, painted in `paintOverChildren` after ScrollArea's scrollbars) that selects the cells it touches (Primary at the press adds to the selection), auto-scrolling near the edges. Rubber-band selection in lists and trees stays out of scope.
- **Auto-scroll.** `ScrollArea::autoScroll(windowPoint, dt)` scrolls toward a point within `kAutoScrollMargin` (24) of the viewport's edge (or past it) at `kAutoScrollMaxSpeed` (1200 units/s) × `min(1, depth / kAutoScrollMargin)`, where depth = `kAutoScrollMargin` − the point's distance inside that edge (a point past the edge has depth `kAutoScrollMargin`), along scrolling axes. The marquee and the drag session call it from a 1/60 s Context timer while the pointer stays there, integrating over the real elapsed `time()`.
- **Drag and drop: one session at a time, Context-wide.**
  - Starting: a widget with a drag source (`setDragSource(prepare)`), or any widget calling the protected `startDrag(e, data, options)` from `handleEvent`. Mouse and pen start after the press moved more than `kDragThreshold` (4); touch needs a long press: the finger held `kLongPressSeconds` (0.5 s) within `kLongPressSlop` (8) units, judged at the first Move past the slop from `Context::time()` minus the Down's time (no timer; a quick swipe pans). The capturer gets `PointerAction::Cancel` (never a click); the session owns the pointer until it ends; hover is cleared and tooltips hide.
  - Targets: each Move hit-tests and asks the hit widget, then its ancestors, `dragOver(e)` until one answers an allowed action; that widget is the target (the previous one gets `dragLeave()`). `Widget`'s default hooks call its `DropHandler`, so plain widgets accept drops without subclassing.
  - Actions: the source allows a set (`DropAction` bits, default Copy | Move); the proposal is Move; Copy while Ctrl is held (Option on Apple), or when Move is not allowed; Link with Ctrl+Shift (Option+Cmd on Apple) when allowed (controller ruling, Task 5: platform conventions). A key event that changes the modifiers (`KeyEvent::mods`, modifier keys arrive as `Key::Unknown` with their mods) re-asks the target at the last position.
  - Ending: Up drops on the target (`drop(e, action)`, true when accepted); `finished(action)` runs with the action, or `Ignore` when cancelled, refused or released over nothing, and only while the source lives. Escape (key-down, no repeat, any window) and pointer Cancel cancel. A destroyed target is forgotten (`ScopedConnection`), a destroyed source reads as null.
  - Feedback: a `DragPreview` (overlay child, not hit-test visible) 12 right and 16 below the pointer shows the label and icon, tagged `refused` while nothing accepts; the cursor is `Arrow` over an accepting target and the new `Cursor::NotAllowed` elsewhere, and the hovered widget's cursor returns at the end.
  - Data: `DragData` holds text by format (`text/plain` is `kTextFormat`), in-app values by format (`std::any`), and files (`kFilesFormat`). Item views carry `kItemsFormat` (`DraggedItems`).
  - Headers (P17): `widget.hpp` forward-declares `DragData`, `DragOptions`, `DragEvent`, `DropHandler` and the opaque `enum class DropAction : std::uint8_t;`; a widget's drag source and drop handler live in a `std::unique_ptr` allocated on first use, so widgets without them grow by one pointer.
- **Item views as sources and targets.** `setDragEnabled(true)`: a press on a selected (or just selected) row and a drag carries all selected keys in view order, with `text/plain` holding their first-column texts one per line and the preview showing the first text plus " (+N)"; the drag start's Cancel clears a pending press, so the release does not collapse the selection; `dragStarting` lets the host add formats or change the options. `setDropEnabled(true)`: the pointer's top quarter of a row is "between, before it", the bottom quarter "between, after it", the middle half "on the item" when `setDropOnItems(true)` (default for TreeView and GridView), else the halves split between before and after; below the last row is "between, at the end". A tree gives the parent and child index (after an expanded parent: its first child). A grid uses the left and right halves of a cell. A table's index is a view index (hosts map it with `keyOfIndex`). The drop filter decides the action (default: this view's own items as a Move, tested with `e.source == this`, nothing else; a tree refuses a drop into a dragged item's own subtree). `DraggedItems::view` is an identity, never dereferenced. The view draws the indicator (part `dropIndicator`: a 2-unit line, or the item's outline) and emits `dropped`; the host changes the model (a tree host with `TreeStore::move`, which keeps expansion and selection through `childMoved`).
- **Between windows** (design §6 "Drag and drop"). `PlatformBackend` gains two optional queries, `windowOrigin(WindowId)` and `windowAt(Vec2)` in screen logical units, returning `nullopt` by default. When both answer, a drag whose pointer is over another window of the same Context targets that window (local coordinates, preview moved into its overlay); the drop runs there. `wb::sdl3::Platform` implements them with `SDL_GetWindowPosition`, preferring the keyboard-focused window among those containing the point; on Wayland (`SDL_GetCurrentVideoDriver()` is `"wayland"`) both return `nullopt`, so drags stay in their window (2c's degraded Wayland mode). 2c extends this capability set for tear-off; embedded hosts without it keep in-window drags.
- **Files and text from the OS** (design: SDL's drop events). `Event` gains `OsDropEvent {OsDropAction action; Vec2 pos; std::string data;}` with `Begin, Move, File, Text, Complete`. `Window::routeEvent` routes it explicitly (position scaled to layout units like a pointer's); it never reaches `routeKeyboard` (P23). `Begin` starts an OS session (source null, allowed Copy, `DragEvent::fromOs` true, empty data: SDL names the files only at the drop), `Move` asks targets (a target that wants files accepts `fromOs` while the data is empty), `File`/`Text` fill the data, `Complete` re-asks the target at its position with the filled data (so a text-only target can refuse files), then drops and ends. An OS drop during an in-app drag is ignored. Dragging out to other apps is not in Layer 2 (design). **Release note:** code that `std::visit`s an `Event` exhaustively must handle `OsDropEvent`.
- **Target:** `widgetbox::core` (Global Constraints).
- **Out of scope, recorded:** dragging out to other apps (design: not Layer 2); a borderless OS preview window that follows the cursor outside every window (2c platform capabilities); list and tree rubber-band selection; tree connector lines; frozen (pinned) columns and column header context menus (a host can attach one with `setContextMenu` on the header).

---

## File Structure

```
include/widgetbox/item_model.hpp    TreeModel::childMoved; TreeStore::move emits it
include/widgetbox/item_view.hpp     keysShiftWithRows, contiguousKeys, shiftKeys, itemsReordered, keyOfIndex;
                                    ViewItem::Cell, ViewItem::Layout, setItemLayout; drag and drop API
include/widgetbox/list_view.hpp     the split flags; re-declared drag helpers
include/widgetbox/tree_view.hpp     childMoved handling; re-declared drag helpers
include/widgetbox/backend.hpp       Cursor::NotAllowed; windowOrigin, windowAt
include/widgetbox/event.hpp         OsDropAction, OsDropEvent, Event variant
include/widgetbox/widget.hpp        Role additions; drag forward declarations; setDragSource, setDropHandler;
                                    dragOver/dragLeave/drop; startDrag
include/widgetbox/context.hpp       dragActive, cancelDrag; drag session state
include/widgetbox/scroll_area.hpp   autoScroll, kAutoScrollMargin, kAutoScrollMaxSpeed
include/widgetbox/table_view.hpp    (new) SortOrder, TableColumn, naturalLess, TableHeader, TableBody, TableView
include/widgetbox/grid_view.hpp     (new) GridView
include/widgetbox/drag_drop.hpp     (new) DropAction, DragData, DragEvent, DragOptions, DropHandler, kItemsFormat,
                                    DraggedItems, DropPosition
include/widgetbox/widgetbox.hpp     includes the new headers
src/core/table_view.cpp, table_header.cpp, grid_view.cpp, drag_drop.cpp   (new)
src/core/item_model.cpp, item_view.cpp, list_view.cpp, tree_view.cpp, input.cpp, focus.cpp, widget.cpp,
  context.cpp, scroll_area.cpp, themes_builtin.cpp
src/sdl3/events.cpp, platform.cpp, include/widgetbox/sdl3.hpp
CMakeLists.txt (library sources are listed; tests are globbed), examples/data_views/main.cpp,
  examples/theme_switcher/themes/widgets.wbtheme
tests/core/test_support.hpp (FakePlatform origins), test_item_view_reorder.cpp, test_table_view.cpp,
  test_table_sort.cpp, test_grid_view.cpp, test_drag_drop.cpp, test_item_view_drag.cpp (new),
  test_item_model.cpp, test_tree_view.cpp, test_scroll_area.cpp, test_theme_file_examples.cpp
tests/sdl3/test_events.cpp, tests/sdl3/test_platform.cpp
README.md, docs/guides/theming.md, docs/superpowers/notes/2026-10-21-layer1a-followups.md
```

---

### Task 1: ItemView reorders and tree moves (2b-1 structural follow-ups)

**Files:**
- Modify: `include/widgetbox/item_view.hpp`, `src/core/item_view.cpp`, `include/widgetbox/list_view.hpp`, `include/widgetbox/item_model.hpp`, `src/core/item_model.cpp`, `include/widgetbox/tree_view.hpp`, `src/core/tree_view.cpp`
- Create: `tests/core/test_item_view_reorder.cpp`
- Test: `tests/core/test_item_model.cpp`, `tests/core/test_tree_view.cpp`

**Interfaces:**
- Consumes: 2b-1 `ItemView` (`itemsInserted`, both `itemsRemoved` overloads, `itemsChanged`, `itemsReset`, `keyAt`, `indexOfKey`, `announce`), `ItemSelection::shiftInserted`/`shiftRemoved`, `TreeStore`, `TreeView` (`spliceIn`, `spliceOut`, `build`, `refreshBranch`, `rowOf_`/`validBelow_`).
- Produces (item_view.hpp, `ItemView`, replacing `keysAreIndices`):
  - protected `virtual bool keysShiftWithRows() const { return false; }`: `itemsInserted`/`itemsRemoved` shift the selection's keys and the recorded keys with the rows.
  - protected `virtual bool contiguousKeys() const { return false; }`: a Shift range is one `add(keyAt(a), keyAt(b))`; otherwise each row's key is added (O(n log n)).
  - protected `void shiftKeys(ItemKey first, std::int64_t delta)`: delta > 0: keys >= first move up by delta (`shiftInserted`); delta < 0: keys in [first, first - delta) are dropped and later keys move down (`shiftRemoved`). Applies to the selection and the recorded current, anchor and press keys. Books only: the following `itemsInserted`, `itemsRemoved` or `itemsReordered` announces (at most one `selectionChanged` and one `currentChanged`).
  - protected `void itemsReordered(std::size_t newCount)`: as Decisions "Reorders". Bound items whose index is >= newCount are unbound; the others get their key from `keyAt` and are marked stale; `++gen_`, `invalidateLayout()`.
  - public `std::optional<ItemKey> keyOfIndex(std::size_t index) const` (nullopt past `count()`; no user code).
  - ItemView records `curKey_`, `anchorKey_`, `PendingPress::key`, `TouchPress::key` whenever it sets the index (`LastPress` is already keyed).
- Produces (list_view.hpp): `ListView` overrides `keysShiftWithRows()` and `contiguousKeys()` to true (no behaviour change).
- Produces (item_model.hpp): `TreeModel::childMoved` (`Signal<ItemKey, std::size_t, ItemKey, std::size_t>`: old parent, old index, new parent, new index). `TreeStore::move` emits only `childMoved`, once, after the item is attached at its new place (the `detached` state is no longer observable from handlers; the Re-entrancy comment is rewritten); it reserves the new parent's children before detaching, closing the notes' bad_alloc residual.
- Produces (tree_view.hpp): a `moved_` `ScopedConnection` and `onMoved(oldParent, oldIndex, newParent, newIndex)` per Decisions "Tree moves".

- [ ] **Step 1: Write the failing tests:**
  - test_item_view_reorder.cpp (a test-only `ItemView` subclass over a vector of keys it can permute, both flags false):
    - "itemsReordered keeps the selection and moves the current row with its key": keys {10..19}, rows 2-4 selected, current key 13; reverse the vector, `itemsReordered(10)`: `selection()` unchanged, `currentIndex() == 6`, `current() == 13`, `currentChanged` and `selectionChanged` not emitted.
    - "itemsReordered rebinds the materialised rows": after the reverse, every bound item's `key()` and `text()` follow the new order after `update(0)`, and the bind count equals the materialised rows.
    - "a Shift range after a reorder uses the anchor's key": anchor key 12, reorder, Shift+click the row of key 15: the selection is the keys of the rows between, in view order.
    - "shiftKeys moves the selection and the current key with an insert": keys are model rows; `shiftKeys(3, 2)` then `itemsReordered(12)`: a selected key 5 is now 7, `current()` follows, one `selectionChanged`, no `currentChanged`.
    - "shiftKeys dropping the current key moves current as a removal does": `currentChanged` once, to the row now at the old index.
    - "a pending press survives itemsReordered and applies to its row at release".
    - "removing the view from a currentChanged handler during itemsReordered is safe" (ASan; CHECK the parent has no children after `update(0)`).
    - "ListView behaves as before with the split flags" (an insert above the selection shifts it; a Shift range of 100000 rows is one range).
  - test_item_model.cpp: rewrite "move emits removed then inserted" as "move emits childMoved once with the old and new places"; replace the three re-entrancy cases ("a handler that removes the moving item during move...", "...removes the target parent...", "a throwing childrenRemoved handler...") with "a childMoved handler that removes the moved item leaves a consistent store" and "a throwing childMoved handler leaves the item moved".
  - test_tree_view.cpp:
    - "a TreeStore move of a shown item keeps its expansion, selection and current row" (a selected, expanded, current folder moved under another expanded parent: rows spliced at the new place with depths updated, no `currentChanged`, no `collapsed`).
    - "a move within one parent reorders the rows".
    - "moving an item under a collapsed parent hides its rows and keeps it expanded for later" (current inside moves to the new parent's row; expanding the parent shows the item expanded).
    - "moving a hidden item under an expanded parent shows its subtree".
    - "a host model emitting remove then insert keeps the 2b-1 behaviour".
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `ItemView::itemsReordered`, no `TreeModel::childMoved`.
- [ ] **Step 3: Implement** as specified (remove `keysAreIndices`; in `item_view.cpp` its uses in the insert and remove shifts become `keysShiftWithRows()` (the stable-key branch of `itemsRemoved` becomes `!keysShiftWithRows()`), and its use in `selectRows` becomes `contiguousKeys()`).
- [ ] **Step 4: Run them to verify they pass.** `build/tests/widgetbox_core_tests -sf="*test_item_view_reorder.cpp,*test_item_model.cpp,*test_tree_view.cpp,*test_list_view.cpp,*test_item_view_input.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_item_view_reorder.cpp,*test_tree_view.cpp,*test_item_model.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): ItemView reorders keep selection and current by key; TreeModel::childMoved keeps a moved subtree's expansion and selection`

---

### Task 2: TableView with a sticky header, resizable columns and cells

**Files:**
- Create: `include/widgetbox/table_view.hpp`, `src/core/table_view.cpp`, `src/core/table_header.cpp`, `tests/core/test_table_view.cpp`
- Modify: `include/widgetbox/item_view.hpp`, `src/core/item_view.cpp` (`ViewItem::Cell`), `include/widgetbox/widget.hpp` (Role), `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Task 1 (`keysShiftWithRows`, `contiguousKeys`), 2b-1 `ItemView` (`keyAt`, `indexOfKey`, `bindItem`, `itemText`, `itemsInserted`/`itemsRemoved`/`itemsChanged`/`itemsReset`, `contentExtent`, `itemBox`, `placeContent`, `translatesOnScroll`, selection API), `ListModel`, `ItemDelegate`, `Widget::refreshCursor`, `PointerEvent::clicks`.
- Produces (widget.hpp): `Role` appends `TableView, TableHeader, GridView` after `ViewItem`.
- Produces (item_view.hpp): `struct ViewItem::Cell { std::string text; std::optional<Icon> icon; float x = 0, w = 0; Align align = Align::Start; Widget* widget = nullptr; };` (`x` relative to the row's left edge) `ViewItem& setCells(std::vector<Cell>)`, `std::span<const Cell> cells() const`. With cells, the row paints each text cell clipped to its box in `paintContent` and arranges each cell widget in its box with `arrangeCached`.
- Produces (table_view.hpp):
  - `enum class SortOrder { Unsorted, Ascending, Descending };`
  - `struct TableColumn { std::string title; float width = 120, minWidth = 32; bool resizable = true, sortable = true, visible = true; Align align = Align::Start; std::size_t modelColumn = static_cast<std::size_t>(-1); std::function<bool(std::size_t, std::size_t)> less; ItemDelegate delegate; };` (`modelColumn` npos: its index when first added; a delegate's `create` adds the cell widget to the row, its `bind` reads `item.index()`/`item.key()`)
  - `class TableHeader : public Widget`: typeName `"TableHeader"`, `Role::TableHeader`, `styleParts()` `{"section", "sortArrow"}`; `Rect sectionRect(std::size_t displayIndex) const` (window units, after the body's horizontal scroll); `static constexpr float kEdgeZone = 4, kTouchEdgeZone = 12;`; `cursor()` is `ResizeH` over an edge (`refreshCursor` on hover moves). A section's look is `theme().resolve("TableHeader", tag(), state, "section")` per section state (Hovered, Pressed, Checked for the sorted column), cached per theme generation.
  - `class TableBody : public ItemView`: typeName `"TableBody"`, `Role::TableView`, rows `"TableRow"`, `setDirections(true, true)`; `contentExtent` is {max(viewport.w, visible widths), count × row height}; `keyAt` maps through the sort permutation (Task 3; identity here); `keysShiftWithRows()`/`contiguousKeys()` true while unsorted; `itemText` reads the first visible column; `placeContent` invalidates the header's paint when the x offset changed. Re-declares the fluent helpers and setters (Global Constraints).
  - `class TableView : public Widget`: `TableView();` `TableView& setModel(std::shared_ptr<ListModel>)`, `ListModel* model() const`, `TableView& setColumns(std::vector<TableColumn>)`, `TableView& addColumn(TableColumn)`, `std::size_t columnCount() const`, `const TableColumn& column(std::size_t) const`, `TableView& setColumnWidth(std::size_t, float)` (clamped to the min width), `TableView& setColumnVisible(std::size_t, bool)`, `TableView& moveColumn(std::size_t from, std::size_t to)`, `TableView& fitColumn(std::size_t)`, `TableView& setStretchLastColumn(bool)`, `TableHeader& header()`, `TableBody& body()`; forwards `setSelectionMode(SelectionMode)`, `selection()`, `current()` (`std::optional<ItemKey>`), `onSelectionChanged(std::function<void()>)`, `onCurrentChanged(std::function<void(std::optional<ItemKey>)>)`, `onActivated(std::function<void(ItemKey)>)`, each returning `TableView&`. `Signal<std::size_t> columnResized; Signal<std::size_t, std::size_t> columnMoved;` with `onColumnResized`, `onColumnMoved`; `setTooltip` re-declared. typeName `"TableView"`, `Role::Generic`. `measure`/`arrange` place header and body with `measureCached`/`arrangeCached`.
- Built-in rules (and widgets.wbtheme, triples `{"TableHeader", "", ""}`, `{"TableHeader", "", "section"}`, `{"TableHeader", "", "sortArrow"}`, `{"TableBody", "", ""}`, `{"TableRow", "", ""}`, `{"TableRow", "inactive", ""}`):
  - `TableHeader {background surface, foreground textMuted, border border, borderWidth 1}` (a bottom line)
  - `TableHeader::section {foreground textMuted, border border, borderWidth 1, padding {itemPadX, itemPadY, itemPadX, itemPadY}}` (a 1-unit right separator); `TableHeader::section:hover {background highlight}`; `TableHeader::section:pressed {backgroundMix pressMix}`; `TableHeader::section:checked {foreground text}`
  - `TableHeader::sortArrow {foreground textMuted}`
  - `TableBody {background surface, focusRing none}`; `TableRow` like `ListRow` (the 2b-1 loop in `addRules` gains the pair `{"TableBody", "TableRow"}`: hover, checked, `inactive` checked, no transition)

- [ ] **Step 1: Write the failing tests** (`test_table_view.cpp`; window 400x200; a 3-column model of 100000 rows, `"r{row}c{col}"`; columns 100, 120, 80; stretch off unless noted):
  - "the header is a sibling of the body and stays put when the body scrolls": `header().parent() == &table`, `body().parent() == &table`; after a vertical scroll `header().bounds().y` is unchanged.
  - "a horizontal scroll moves the header sections with the cells": body offset x 50: `sectionRect(0).x == table.bounds().x - 50` and row 0's first cell starts there too, in the same update.
  - "cells show each column's model text at the column's x".
  - "dragging a section edge resizes the column and clamps to its min width": `columnResized(0)` once, at the release.
  - "the cursor is ResizeH over a section edge and Arrow elsewhere" (FakePlatform cursor).
  - "a double click on an edge fits the column": width = the widest of the title and the materialised cells' text widths plus the section padding.
  - "the last column stretches to the viewport": the last width is the viewport minus the others; with stretch off the content width is 300.
  - "a table narrower than its columns scrolls horizontally and no column goes below its min width".
  - "hidden columns take no space"; "moveColumn reorders sections and cells and emits columnMoved".
  - "a per-column delegate places its widget in the cell": a Checkbox column; the checkbox's bounds lie in the cell box.
  - "a 100000-row table binds only visible rows when scrolling": each one-row scroll step calls `text` exactly once per visible column (one row binds) (P7).
  - "TableView forwards selection and currentChanged with an optional key": a click selects row 3, `onCurrentChanged` receives `std::optional<ItemKey>{3}`; `setModel(nullptr)` delivers `std::nullopt`.
  - "removing the table while resizing a column is safe" (ASan; CHECK the parent has no children and the cursor is restored).
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `widgetbox/table_view.hpp`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places.
- [ ] **Step 4: Run them to verify they pass.** `build/tests/widgetbox_core_tests -sf="*test_table_view.cpp,*test_theme_file_examples.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_table_view.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): TableView with a sticky header, resizable, hideable and movable columns and per-column cells`

---

### Task 3: Table sorting and header column dragging

**Files:**
- Modify: `include/widgetbox/table_view.hpp`, `src/core/table_view.cpp`, `src/core/table_header.cpp`
- Test: `tests/core/test_table_sort.cpp` (new)

**Interfaces:**
- Consumes: Task 2; Task 1 (`shiftKeys`, `itemsReordered`, the split flags).
- Produces (table_view.hpp): `bool naturalLess(std::string_view a, std::string_view b);` `TableView& setSort(std::size_t column, SortOrder)`, `std::optional<std::size_t> sortColumn() const`, `SortOrder sortOrder() const`, `TableView& setSortingEnabled(bool)` (default true), `Signal<std::size_t, SortOrder> sortChanged;` with `onSortChanged`. `TableBody::keyAt(i)` is the permutation's model row; `indexOfKey` uses the inverse permutation. Model handlers while sorted: rows inserted → `shiftKeys(first, n)`, re-sort, `itemsReordered(count)`; removed → `shiftKeys(first, -n)`, re-sort, `itemsReordered(count)`; changed → re-sort, `itemsReordered(count)`; reset → `itemsReset` (as unsorted). Header section drag (Decisions) emits `columnMoved` on release.

- [ ] **Step 1: Write the failing tests** (`test_table_sort.cpp`):
  - "naturalLess orders digit runs by value and ignores ASCII case": `file2 < file10`, `File3 < file4`, `a01 < a1` (ties broken by bytes), a 25-digit run orders by value against a 24-digit one; irreflexive on 200 strings from a fixed-seed local LCG (no `std::` distributions, so every standard library draws the same strings), transitivity checked on all triples of 20 (P10).
  - "clicking a header sorts ascending then descending": first visible row after each click; `sortChanged(1, Ascending)` then `(1, Descending)`.
  - "a column's less comparator is used".
  - "sorting 100000 rows reads each row's text once": the model's `text` call count for the sort column, snapshotted in a `sortChanged` handler, rose by exactly 100000 (P9).
  - "a sort keeps the selection and current on the same model rows": and emits neither `currentChanged` nor `selectionChanged` (P11).
  - "rows inserted while sorted land in sorted position" (and a selected model row's key shifted by the insert stays selected on the same data); "rows removed while sorted leave the order intact".
  - "SortOrder Unsorted restores model order"; "an unsortable column ignores clicks"; "setSortingEnabled(false) ignores clicks".
  - "dragging a section past its neighbour moves the column": `columnMoved(0, 1)` at the release; a press and release without moving sorts instead.
  - "removing the table from a sortChanged handler is safe" (ASan; CHECK the parent has no children after `update(0)`).
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `wb::naturalLess`.
- [ ] **Step 3: Implement** as specified (the sort arrow part is drawn at the sorted section's right, up for ascending).
- [ ] **Step 4: Run them to verify they pass.** `build/tests/widgetbox_core_tests -sf="*test_table_sort.cpp,*test_table_view.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_table_sort.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): table sorting by natural order or comparators, keeping selection on model rows; header column dragging`

---

### Task 4: GridView, marquee selection and auto-scroll

**Files:**
- Create: `include/widgetbox/grid_view.hpp`, `src/core/grid_view.cpp`, `tests/core/test_grid_view.cpp`
- Modify: `include/widgetbox/scroll_area.hpp`, `src/core/scroll_area.cpp` (`autoScroll`), `include/widgetbox/item_view.hpp`, `src/core/item_view.cpp` (`ViewItem::Layout`, `setItemLayout`, tile painting), `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`
- Test: `tests/core/test_scroll_area.cpp`

**Interfaces:**
- Consumes: 2b-1 `ItemView` (`contentExtent`, `itemBox`, `visibleRange`, `handleItemKey`, `moveCurrent`, `rowHeight`, `scrollToIndex`, `indexAt`), Task 1 (`keysShiftWithRows`, `contiguousKeys`: both true), `ScrollArea::setArrangeOffset`, `pendingScrollOffset`, `paintOverChildren`, `ListModel`, Context timers.
- Produces (scroll_area.hpp): `static constexpr float kAutoScrollMargin = 24, kAutoScrollMaxSpeed = 1200;` `bool autoScroll(Vec2 windowPoint, float dtSeconds)`: scrolls along each scrolling axis by `kAutoScrollMaxSpeed * dt * min(1, depth / kAutoScrollMargin)` toward the edge the point is within the margin of (or past), depth as in Decisions; returns whether the offset changed (a user scroll: it stops a fling and drops pending requests).
- Produces (item_view.hpp): `enum class ViewItem::Layout { Row, Tile };` `ViewItem::Layout ViewItem::itemLayout() const`; protected `static void ItemView::setItemLayout(ViewItem&, ViewItem::Layout)` (repaints on a change). A tile paints the icon fitted in the top square (cell width minus padding), the text below, centred, one elided line.
- Produces (grid_view.hpp): `class GridView : public ItemView`: `GridView();` `GridView& setModel(std::shared_ptr<ListModel>)`, `ListModel* model() const`, `GridView& setCellSize(Size)` (default `{96, 112}`; keeps the current cell shown), `Size cellSize() const`, `GridView& setCellSpacing(float)` (default 8), `std::size_t columns() const` (as of the last layout), `std::optional<Rect> marquee() const`; overrides `contentExtent`, `itemBox`, `visibleRange` (whole grid rows), `handleItemKey`, `arrange` (keeps the first visible row across a column change with `setArrangeOffset`, no user code), `paintOverChildren` (ScrollArea's first, then the marquee). Re-declares the fluent helpers and setters (Global Constraints). typeName `"GridView"`, `Role::GridView`, items `"GridCell"`, `styleParts()` `{"thumb", "marquee"}`.
- Built-in rules (and widgets.wbtheme, triples `{"GridView", "", ""}`, `{"GridView", "", "marquee"}`, `{"GridCell", "", ""}`, `{"GridCell", "inactive", ""}`):
  - `GridView {background surface, focusRing none, padding all(8)}`
  - `GridView::marquee {background highlight, border primary, borderWidth 1}`
  - `GridCell {background transparent, foreground text, radius radiusMd, padding all(6), focusRing {palette.focusRing, 2, -2}}` (no transition: cells are pooled, P12); `GridCell:hover {background highlight}`; `GridCell:checked {background selected}`; `GridCell.inactive:checked {background inactive}`

- [ ] **Step 1: Write the failing tests** (`test_grid_view.cpp`; window 400x300):
  - "cells flow into as many columns as fit": `columns() == 3`; cell 4's box is row 1, column 1: `x == bounds.x + 8 + 104`, `y == bounds.y + 8 + 120`.
  - "a narrower window reflows the cells and keeps the first visible row at the top": scrolled so cell 30 starts the first visible row, resize to 2 columns: the first visible row holds cell 30's new row (P15).
  - "a 100000-cell grid materialises only visible cells": the bound items (`itemAt` over [0, count)) number at most `(ceil(viewport.h / 120) + 1) * columns() + 2 * kOverscan`, and one grid-row scroll binds at most `columns()` cells (P14).
  - "Left and Right move by one, Up and Down by a row"; "PageDown moves by the visible rows".
  - "setCellSize changes the columns and keeps the current cell visible".
  - "a cell shows its icon fitted in the top square and its text below".
  - "a marquee over empty space selects the cells it touches"; "Primary marquee adds to the selection"; "a marquee past the bottom edge auto-scrolls" (stepped with `update(1.0 / 60)`, simulated time).
  - test_scroll_area: "autoScroll scrolls toward a point near the edge at a speed growing with depth": 12 units inside the bottom edge, `dt` 0.1: offset rises by 60; past the edge, by 120; at the centre it does not move.
  - "removing the grid during a marquee is safe" (ASan; CHECK the parent has no children and no timer fires afterwards).
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `widgetbox/grid_view.hpp`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places.
- [ ] **Step 4: Run them to verify they pass.** `build/tests/widgetbox_core_tests -sf="*test_grid_view.cpp,*test_scroll_area.cpp,*test_theme_file_examples.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_grid_view.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): virtualized thumbnail GridView with 2D keys and marquee selection; ScrollArea auto-scroll`

---

### Task 5: The drag-and-drop framework

**Files:**
- Create: `include/widgetbox/drag_drop.hpp`, `src/core/drag_drop.cpp`, `tests/core/test_drag_drop.cpp`
- Modify: `include/widgetbox/widget.hpp`, `src/core/widget.cpp`, `include/widgetbox/context.hpp`, `src/core/context.cpp`, `src/core/input.cpp` (the session owns its pointer), `src/core/focus.cpp` (Escape, modifier re-ask in `routeKeyboard`), `include/widgetbox/backend.hpp` (`Cursor::NotAllowed`), `src/sdl3/platform.cpp` (`SDL_SYSTEM_CURSOR_NOT_ALLOWED` in `systemCursor`), `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Task 4 (`autoScroll`), 2b-1 (`PointerEvent::mods`, `KeyEvent::mods`, `Widget::captureWithin(const PointerEvent&)`, `Context::appleModifiers()`), `Context::addTimer`, `Window::overlay()`.
- Produces (drag_drop.hpp):
  - `enum class DropAction : std::uint8_t { Ignore = 0, Copy = 1, Move = 2, Link = 4 };` `constexpr std::uint8_t operator|(DropAction, DropAction);`
  - `inline constexpr std::string_view kTextFormat = "text/plain", kFilesFormat = "files";`
  - `class DragData`: `DragData& setText(std::string format, std::string text)`, `std::optional<std::string_view> text(std::string_view format) const`, `template <class T> DragData& setValue(std::string format, T value)` (stored as `std::any`), `template <class T> const T* value(std::string_view format) const`, `DragData& addFile(std::string path)` (also marks `kFilesFormat`), `std::span<const std::string> files() const`, `bool has(std::string_view format) const`, `std::vector<std::string> formats() const`.
  - `struct DragEvent { Vec2 pos; const DragData& data; Widget* source; std::uint8_t allowed; DropAction proposed; PointerType pointerType; Modifiers mods; bool fromOs = false; };`
  - `struct DragOptions { std::uint8_t allowed = DropAction::Copy | DropAction::Move; std::string label; std::optional<Icon> icon; std::function<void(DropAction)> finished; };`
  - `struct DropHandler { std::function<DropAction(const DragEvent&)> over; std::function<void()> leave; std::function<bool(const DragEvent&, DropAction)> drop; };`
  - `inline constexpr float kDragThreshold = 4; inline constexpr double kLongPressSeconds = 0.5; inline constexpr float kLongPressSlop = 8;`
- Produces (widget.hpp):
  - forward declarations: `enum class DropAction : std::uint8_t; class DragData; struct DragOptions; struct DragEvent; struct DropHandler;` (widget.hpp does not include drag_drop.hpp; drag_drop.hpp includes widget.hpp's dependencies only).
  - public: `Widget& setDragSource(std::function<bool(DragData&, DragOptions&)> prepare)` (null clears), `Widget& setDropHandler(DropHandler)` (all empty clears); both stored in a `std::unique_ptr<detail::DragHooks>` allocated on first use.
  - protected: `virtual DropAction dragOver(const DragEvent&)` (default: the handler's `over`, else Ignore), `virtual void dragLeave()`, `virtual bool drop(const DragEvent&, DropAction)`, `bool startDrag(const PointerEvent& e, DragData data, DragOptions o)` (overload without options; from `handleEvent` while `captureWithin(e)`; false otherwise, or while a drag is active).
- Produces (context.hpp): `bool Context::dragActive() const`, `void Context::cancelDrag()`; the session (source, its `ScopedConnection`, pointer key, window, data, options, target with its `ScopedConnection`, preview, Down time and position, auto-scroll timer) is private Context state, cancelled in `~Context`.
- Produces (backend.hpp): `PlatformBackend::Cursor` appends `NotAllowed`.
- Produces: `DragPreview` (internal overlay widget, typeName `"DragPreview"`, not hit-test visible). Built-in rules (and widgets.wbtheme, triples `{"DragPreview", "", ""}`, `{"DragPreview", "refused", ""}`): `DragPreview {background surfaceRaised, foreground text, border border, borderWidth 1, radius radiusSm, padding {itemPadX, itemPadY, itemPadX, itemPadY}, shadow elevation2}`; `DragPreview.refused {foreground textMuted}`.

- [ ] **Step 1: Write the failing tests** (`test_drag_drop.cpp`; panel A is a source with text "hello", panel B a drop handler accepting Copy and Move):
  - "a drag source starts after the threshold and the target receives over and drop": a 3-unit Move starts nothing; a 10-unit Move gives `dragActive()`; over B `over` sees `text(kTextFormat) == "hello"`; the release on B drops with Move and `finished(Move)`.
  - "Primary held proposes Copy and Primary+Shift Link when allowed".
  - "the innermost accepting widget is the target and leave fires when it changes".
  - "Escape cancels the drag and finished gets Ignore"; "releasing over nothing finishes with Ignore"; "a refused drop finishes with Ignore"; "a pointer Cancel cancels".
  - "the source no longer gets the pointer once the drag starts": a Button source got Cancel and never `activate()`.
  - "the preview follows the pointer with the label and is tagged refused over no target"; it is gone after the drop.
  - "the cursor shows NotAllowed over no target and is restored after the drop" (FakePlatform cursor).
  - "a drag near a scroll area edge auto-scrolls it" (stepped with `update(1.0 / 60)`).
  - "touch drags start after a long press and a quick swipe pans instead": inside a ScrollArea, a 20-unit touch Move at once pans; Down, `update(0.6)`, then a 20-unit Move drags (P18).
  - "a modifier change during a drag re-asks the target" (a `KeyEvent{Key::Unknown, true, false, {.ctrl = true}}`).
  - "startDrag from a subclass hands the pointer to the session"; "startDrag without the pointer's capture returns false".
  - "destroying the source during a drag is safe and finished is not called" (ASan); "destroying the target during a drag is safe" (ASan; the next Move finds no target, the cursor is NotAllowed); "a drop handler that removes the target is safe" (ASan; `finished` runs once).
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `widgetbox/drag_drop.hpp`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places and the SDL cursor mapping.
- [ ] **Step 4: Run them to verify they pass.** `build/tests/widgetbox_core_tests -sf="*test_drag_drop.cpp,*test_input.cpp,*test_focus.cpp,*test_theme_file_examples.cpp,*test_hostile_macros.cpp"`, the whole suite, `ctest --test-dir build-clang`, `build-text-asan/tests/widgetbox_core_tests -sf="*test_drag_drop.cpp,*test_input.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): drag-and-drop framework: drag sources, drop handlers, preview, cursor, cancel and auto-scroll`

---

### Task 6: Drag and drop in the item views

**Files:**
- Modify: `include/widgetbox/drag_drop.hpp`, `include/widgetbox/item_view.hpp`, `src/core/item_view.cpp`, `include/widgetbox/list_view.hpp`, `include/widgetbox/tree_view.hpp`, `src/core/tree_view.cpp`, `include/widgetbox/grid_view.hpp`, `src/core/grid_view.cpp`, `include/widgetbox/table_view.hpp`, `src/core/table_view.cpp`, `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`
- Test: `tests/core/test_item_view_drag.cpp` (new)

**Interfaces:**
- Consumes: Task 5 (`startDrag`, `dragOver`, `dragLeave`, `drop`, `DragData`), Task 1 (`keyOfIndex`, `TreeModel::childMoved`), Tasks 2-4, 2b-1 views (`pending_`/`touch_` presses, `handleItemPress`, `itemText`).
- Produces (drag_drop.hpp, which now includes item_model.hpp): `inline constexpr std::string_view kItemsFormat = "widgetbox/items";` `struct DraggedItems { const Widget* view; std::vector<ItemKey> keys; };` (`view` is an identity, never dereferenced) `struct DropPosition { enum class Kind { Between, OnItem }; Kind kind = Kind::Between; ItemKey parent = kRootItem; std::size_t index = 0; ItemKey item = kRootItem; };` (`index` is a view index for lists, grids and tables; a child index under `parent` for trees)
- Produces (item_view.hpp, `ItemView`): `ItemView& setDragEnabled(bool)` (default false), `ItemView& setDropEnabled(bool)` (default false), `ItemView& setDropOnItems(bool)` (default false; TreeView and GridView true), `ItemView& setDropFilter(std::function<DropAction(const DragEvent&, const DropPosition&)>)`, `std::optional<DropPosition> dropIndicator() const`; `Signal<const std::vector<ItemKey>&, DragData&, DragOptions&> dragStarting; Signal<const DragEvent&, const DropPosition&, DropAction> dropped;` with `onDragStarting`, `onDropped`. `ItemView::styleParts()` is `{"thumb", "dropIndicator"}`; GridView's `{"thumb", "marquee", "dropIndicator"}`. ListView, TreeView, GridView and TableBody re-declare the four setters and two helpers; TableView forwards them to `body()`.
- Built-in rules (and widgets.wbtheme, triples `{"ListView", "", "dropIndicator"}`, `{"TreeView", "", "dropIndicator"}`, `{"GridView", "", "dropIndicator"}`, `{"TableBody", "", "dropIndicator"}`): `<View>::dropIndicator {background primary, border primary, borderWidth 2}` for each.

- [ ] **Step 1: Write the failing tests** (`test_item_view_drag.cpp`):
  - "dragging selected rows carries their keys and text": rows 2-4 selected, a drag from row 3: `DraggedItems::keys == {2, 3, 4}`, text `"Row 2\nRow 3\nRow 4"`, preview label `"Row 2 (+2)"`, and the selection is still rows 2-4 after the drop (the pending press was cleared).
  - "dropping between rows reports the insertion index": the top quarter of row 5 gives Between 5, the bottom quarter Between 6, below the last row Between `count()`; with `setDropOnItems(true)` the middle gives OnItem 5.
  - "a tree reports the parent and child index, and OnItem in the middle": after an expanded parent's row its first child.
  - "a tree refuses a drop into a dragged item's own subtree".
  - "a tree drop applied with TreeStore::move keeps the moved items selected, expanded and current" (P22).
  - "a grid reports the index before or after a cell and OnItem in the middle".
  - "a sorted table's drop index maps to a model row with keyOfIndex".
  - "the drop indicator follows the position and clears on leave".
  - "the default filter accepts only this view's items as a move": a second ListView's items are refused, and so is a `kItemsFormat` value whose source was destroyed (P20).
  - "dragStarting may add formats and change the label".
  - "a filter lets a list drop onto a tree and dropped fires there".
  - "a touch long press on a row starts a drag of the selection".
  - "a drag near the bottom edge auto-scrolls the list".
  - "removing the source view's rows in dropped is safe" (ASan; CHECK `count()` and that `finished` ran once).
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `ItemView::setDragEnabled`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places.
- [ ] **Step 4: Run them to verify they pass.** `build/tests/widgetbox_core_tests -sf="*test_item_view_drag.cpp,*test_list_view.cpp,*test_tree_view.cpp,*test_grid_view.cpp,*test_table_view.cpp,*test_theme_file_examples.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_item_view_drag.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): item views as drag sources and drop targets with drop positions, indicators and filters`

---

### Task 7: Drags between windows and drops from the OS

**Files:**
- Modify: `include/widgetbox/backend.hpp`, `include/widgetbox/event.hpp`, `src/core/drag_drop.cpp`, `src/core/input.cpp` (`routeEvent`'s `OsDropEvent` branch), `src/core/context.cpp`, `include/widgetbox/sdl3.hpp`, `src/sdl3/platform.cpp`, `src/sdl3/events.cpp`, `tests/core/test_support.hpp` (FakePlatform)
- Test: `tests/core/test_drag_drop.cpp`, `tests/sdl3/test_events.cpp`, `tests/sdl3/test_platform.cpp`

**Interfaces:**
- Consumes: Task 5's session; `Window::routeEvent` (input.cpp).
- Produces (backend.hpp): `virtual std::optional<Vec2> PlatformBackend::windowOrigin(WindowId)` (the window's content top-left in screen logical units) and `virtual std::optional<WindowId> PlatformBackend::windowAt(Vec2 screenLogical)` (the window of this platform under the point); both default to `std::nullopt`. An unknown id returns `nullopt`.
- Produces (event.hpp): `enum class OsDropAction { Begin, Move, File, Text, Complete };` `struct OsDropEvent { OsDropAction action; Vec2 pos; std::string data; };` appended to `Event`. `Window::routeEvent` handles it in its own branch (pos scaled like a pointer's) and hands it to the session; it never reaches `routeKeyboard` or a widget's `handleEvent`.
- Produces (sdl3): `Platform::windowOrigin`/`windowAt` per Decisions; `translateEvent` maps `SDL_EVENT_DROP_BEGIN`, `_POSITION`, `_FILE`, `_TEXT`, `_COMPLETE` (positions scaled like mouse positions, a null `data` as `""`).
- FakePlatform: `std::map<WindowId, Vec2> origins;` and `std::map<WindowId, Size> sizes;` answer both queries (`windowAt` returns the first window whose origin-and-size rect holds the point).

- [ ] **Step 1: Write the failing tests:**
  - test_drag_drop: "a drag crosses into another window when the platform reports window positions": window 1 at (0, 0) and window 2 at (500, 0), each 400x300; a drag from window 1 moved to x 520 drops on window 2's target at local x 20; the preview is in window 2's overlay.
  - "without window positions a drag stays in its window".
  - "closing the window under a cross-window drag ends it safely" (ASan): `finished(Ignore)`, no preview left in window 1's overlay.
  - "an OS file drop reaches the target under the pointer with the files": Begin, Move, two Files, Complete: `files() == {"a.png", "b.png"}`, `fromOs`, `source == nullptr`, action Copy; the target's `over` ran again at Complete with the files (P24).
  - "an OS text drop sets text/plain"; "a text-only target refuses an OS file drop at Complete"; "an OS drop over nothing is ignored"; "an OS drop during an in-app drag is ignored".
  - "an OsDropEvent never reaches the focused widget": a focused TextField's `handleEvent` sees no OsDropEvent (P23).
  - test_events: "drop events become OsDropEvents" (each type, with scaled positions; ctest lists it as `sdl3: drop events become OsDropEvents`) (P25).
  - test_platform: "windowOrigin follows SDL_GetWindowPosition and windowAt finds that window" (offscreen driver; `SDL_SetWindowPosition`, `SDL_SyncWindow`, then `windowOrigin` equals `SDL_GetWindowPosition`'s answer, P26); "an unknown window has no origin".
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `wb::OsDropEvent`.
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `build/tests/widgetbox_core_tests -sf="*test_drag_drop.cpp,*test_input.cpp"`, `ctest --test-dir build-clang -R sdl3 --output-on-failure`, the whole suites (`ctest --test-dir build`, `ctest --test-dir build-clang`), `ctest --test-dir build-asan-sdl3 -R sdl3`, `build-text-asan/tests/widgetbox_core_tests -sf="*test_drag_drop.cpp"`.
- [ ] **Step 5: Commit.** `feat: drags between windows where the platform reports window positions; files and text dropped from the OS`

---

### Task 8: The asset-browser example, docs, dispositions, CI

**Files:**
- Modify: `examples/data_views/main.cpp`, `README.md`, `docs/guides/theming.md`, `docs/superpowers/notes/2026-10-21-layer1a-followups.md`

**Interfaces:**
- Consumes: everything above; no new library API (a missing one is a gap in an earlier task: fix it there).
- The example becomes a composition of building blocks (nothing in the library knows about assets): a horizontal Splitter of a folder TreeView (drops of items onto a folder move them in the host's data; folder drags reorder with `TreeStore::move`, keeping expansion and selection) and a right pane with a Toolbar (a Dropdown "Grid / Details", a Slider for the cell size) over either a `GridView` or a `TableView` (Name, Type, Size columns; Size sorted by a numeric `less`) of 100 000 generated assets, whose 16 procedural 64x64 RGBA thumbnails are made with `Context::createTexture` (`Icon::monochrome = false`); an "Inspector" Panel with a field that accepts `kItemsFormat` drags (shows the asset name) and OS file drops (shows the paths). 2b-1's list and tree checks stay.
- The smoke run (`WIDGETBOX_APP_SMOKE_ITERATIONS=3`) adds queued real input: Details view, a click on the Size header sorts (the first row is the smallest), a drag of the Name edge widens it, the Grid view, a marquee over the first cells selects them, a drag of a grid cell (Down, three Moves, Up) onto the inspector field sets its text, Escape mid-drag cancels a second drag, an `OsDropEvent` sequence over the field shows the path, a tree row dragged between two others reorders the folders and stays selected and expanded.

- [ ] **Step 1: Extend the example and its smoke checks.** `ctest --test-dir build-clang -R example_data_views` fails until they pass.
- [ ] **Step 2: Implement** them.
- [ ] **Step 3: Update the docs and the notes.** README: the Layer 2b-2 widgets and services, and the release notes that `Event` gained `OsDropEvent`, that `ItemView::keysAreIndices` became `keysShiftWithRows`/`contiguousKeys`, and that `TreeStore::move` emits `childMoved` instead of removed plus inserted. theming.md section 2's parts table: TableHeader (`section`, `sortArrow`), TableBody, TableRow, GridView (`marquee`), GridCell, the `dropIndicator` parts, DragPreview (`refused`). Notes: update the 2b rows of the 2b-1 table in place (sticky header now done); mark done in place, with the task, the two "From the 2b-1 final review (structural, for 2b-2)" items (Task 1) and the `TreeStore::move` bad_alloc residual (Task 1); add a "From Layer 2b-2" section for anything new. Duplicate no row.
- [ ] **Step 4: Verify.** `grep -nE '(->|\.)(measure|arrange)\(' src/core/*.cpp`: the table, header, body and grid appear only through the cached forms. Then `ctest --test-dir build --output-on-failure`, `ctest --test-dir build-clang`, `ctest --test-dir build-text-asan`, `ctest --test-dir build-asan-sdl3`, `cmake -DJOB=default -P tools/ci/run.cmake`, `cmake -DJOB=tsan -P tools/ci/run.cmake`, `cmake -DJOB=android -P tools/ci/run.cmake` (the mobile smoke, with 2b-1's list swipe, still passes; the only device step).
- [ ] **Step 5: Commit.** `feat(examples): asset-browser composition of tree, grid, table and drag and drop; docs and dispositions for Layer 2b`

---

## Disposition (2b scope)

| Scope item | Where |
|---|---|
| Virtualization core | 2b-1 Tasks 5, 7 |
| Tree view | 2b-1 Task 9 |
| List | 2b-1 Tasks 7-8 |
| Reorders keeping selection; tree moves keeping expansion (notes, 2b-1 final review) | 2b-2 Task 1 |
| Table with sortable, resizable columns | 2b-2 Tasks 2-3 |
| Thumbnail grid | 2b-2 Task 4 |
| Drag-and-drop framework: in-app, view items, between windows, OS files in | 2b-2 Tasks 5-7 |
| Dragging out to other apps | Not in Layer 2 (design §6) |
| Sticky table header as a sibling of the viewport (notes, From Layer 2a) | 2b-2 Task 2 |
| Performance: 100k-row tree and table scrolling (design §8) | 2b-1 Tasks 7, 9; 2b-2 Tasks 2-3 (counted) |
| A borderless OS preview window outside every window | 2c (platform capabilities) |
| List and tree rubber-band selection, frozen columns, tree connector lines | Out of scope (Decisions) |

---

## Revision log

Preflight rulings (`.superpowers/sdd/2026-10-24-layer2b2-table-grid-dnd/preflight.md`) and final-review fixes are recorded here as they are applied, in the 2a plans' form ("P1: what changed (where)").

- Controller ruling (2b-1 Task 6): enumerators named `None` collide with the X11 `None` macro (tests/core/test_hostile_macros.cpp); renamed `SortOrder::Unsorted` and `DropAction::Ignore`, following draw.hpp's `Invalid`.
- Controller ruling (2b-1 Task 8): forwarded `onCurrentChanged` takes `std::optional<ItemKey>` (nullopt when there is no current row).

Preflight (written before 2b-1 was implemented; reconciled with the merged 2b-1 code):

- P1: new Task 1 splits `keysAreIndices` into `keysShiftWithRows()`/`contiguousKeys()`, adds `shiftKeys(first, delta)`, `itemsReordered(newCount)` (selection kept, current/anchor/presses re-derived from recorded keys, bound items stale, `currentChanged` only on a key change) and public `keyOfIndex` (notes I3) (Decisions, Task 1).
- P2: new Task 1 adds `TreeModel::childMoved`, emitted once by `TreeStore::move` after the move; TreeView splices in four cases without forgetting; the four `move` signal and re-entrancy tests are rewritten; `move` reserves before detaching (notes I4, bad_alloc residual) (Decisions, Task 1).
- P3: tasks renumbered 1-8; Review Focus, Disposition and Consumes references follow (all).
- P4: TableView forwards `onCurrentChanged(std::optional<ItemKey>)` and `setSelectionMode(SelectionMode)`; TableBody, GridView and TableView declare the inherited fluent helpers and setters (Global Constraints, Tasks 2, 4).
- P5: TableBody's flags are true while unsorted, false while sorted; sorted model changes go `shiftKeys` + re-sort + `itemsReordered(count())` (Decisions, Tasks 2, 3).
- P6: the header repaints from `TableBody::placeContent` on an x-offset change (Decisions, Task 2).
- P7: a one-row scroll step costs exactly one `text` call per visible column; ASan safety tests also CHECK the end state (Tasks 1-6).
- P8: Step 4 runs each task's files with `-sf="..."` before the whole suite (ctest `-R` matches case names) (Global Constraints, all tasks).
- P9: the 100000-read sort count is snapshotted in a `sortChanged` handler (Task 3).
- P10: `naturalLess` compares digit runs as strings (no integer parse); a 25-digit case; fixed-seed local LCG for the samples (Decisions, Task 3).
- P11: a sort emits neither `currentChanged` nor `selectionChanged`, asserted (Decisions, Task 3).
- P12: `GridCell` has no `transitionSeconds` (pooled cells, 2b-1 P13) (Global Constraints, Task 4).
- P13: `ViewItem::Layout { Row, Tile }` with protected `ItemView::setItemLayout` replaces "tile layout set by GridView" (ViewItem setters are ItemView's) (Decisions, Task 4).
- P14: the grid materialisation test counts bound items with `itemAt`, not children (parked pool items) (Task 4).
- P15: a column-count change keeps the first visible row at the top via `setArrangeOffset` in `GridView::arrange`; new reflow assertion (Decisions, Task 4).
- P16: autoScroll depth = margin minus distance inside the edge; a past-the-edge case; the marquee paints after ScrollArea's scrollbars (Decisions, Task 4).
- P17: `widget.hpp` forward-declares the drag types (opaque `DropAction`); hooks live in a lazily allocated `unique_ptr` (Decisions, Task 5).
- P18: the long press is judged at the Move from `Context::time()`; timer-driven tests step `update(dt)` (Decisions, Tasks 4, 5).
- P19: Task 6 Files add the view headers and `table_view.cpp`; the drag setters and helpers are re-declared, TableView forwards them (Task 6).
- P20: the default drop filter tests `e.source == this`; `DraggedItems::view` is an identity only; new refusal case for a destroyed source (Decisions, Task 6).
- P21: tables drag the first visible column's text and report view indices that hosts map with `keyOfIndex`; new test (Decisions, Task 6).
- P22: new test: a tree drop applied with `TreeStore::move` keeps selection, expansion and current (Task 6).
- P23: `Window::routeEvent` routes `OsDropEvent` in its own branch (its `else` sends everything else to `routeKeyboard`); new test (Decisions, Task 7).
- P24: at an OS Complete the target is re-asked `dragOver` with the filled data before `drop`; new refusal test (Decisions, Task 7).
- P25: SDL test names drop the `sdl3: ` prefix ctest adds; the SDL filter is `-R sdl3` (Global Constraints, Task 7).
- P26: the `windowOrigin` platform test syncs and compares with `SDL_GetWindowPosition` (Task 7).
- P27: Task 8 marks notes I3, I4 and the `TreeStore::move` bad_alloc residual done, and README gains the two API release notes (Task 8).
- Controller ruling (Task 4): `ViewItem::itemLayout()` (not `layout()`, which hid `Widget::layout()`); `GridView::setCellSpacing`/`cellSpacing()` (not `setSpacing`, which hid `ScrollArea::setSpacing`); Escape cancels a marquee and restores the prior selection; the marquee is Multi-only.
- Controller ruling (Task 5): drag modifiers follow platform conventions (Ctrl/Ctrl+Shift; Apple Option/Option+Cmd); a drag source does not take a press whose Down an interactive descendant consumed.
- Final review I1: the source view keeps an active drag's `DraggedItems` keys current (list, grid and table keys shift with inserted and removed rows, removed keys leave, a sort changes none; a tree drops removed items' keys; a model reset cancels the drag), through the protected `Widget::sourceDragData()` (the session's data, for its source only, until the drop begins).
- Final review I2: `windowOrigin`/`windowAt` use one global desktop space (SDL's global window coordinates); the new `PlatformBackend::windowScale` gives a window's desktop units per logical unit, and the session maps a local point as origin + local * scale * userScale and back; FakePlatform has per-window scales; the notes' "a few units off" entry is corrected.
- Final review I3: an item view's `DropHandler` whose `over` accepted and later refuses hears `leave` once.
- Final review M1: `TableView` forwards `setSelection`, `clearSelection` and `scrollToIndex`.
- Final review M2: Escape (key-down, no repeat) is offered first, without bubbling, to each enabled widget holding a pointer of the window other than the focused one (after the drag session's own check); `TableHeader` cancels a press, column drag or resize there (a resize restores its width, no `columnResized`).
- Final review M3: Android Back and gamepad B cancel a drag like Escape (`Context::dragKey` takes the `Event`).
- Final review M4: a sorted `TableBody` with no drop filter refuses Between positions of its own items (`refusesDrop`; OnItem and host filters unaffected; protected `ItemView::hasDropFilter`).
- Final review M5: a touch Down on a row of a drag-enabled item view is consumed, so the row drag wins over a drag-source ancestor; panning is unchanged.
- Final review M6: without window positions, an Up or Cancel of the drag's pointer reported by another window of the Context cancels the drag (`finished` Ignore); an Up in the origin drops as before.
- Final review M7: a header column drag held near the body's left or right edge auto-scrolls it horizontally (1/60 s timer), with the drag's travel including the scroll.
- Final review M8: `ScrollArea::kAutoScrollFrame`, `kAutoScrollMaxStep` and the public `nearAutoScrollEdge` serve the grid's marquee, the drag session and the header.
- Final review M9: `DragOptions::finished` takes `const DragResult&` (`action`, `window` the drag ended over or null, `desktopPos` in the desktop space when known); callers, tests and README updated.
- Final review M10: tests for a drag over a window with a modal Dialog (behind refused, inside accepted) and for a Menu open during a drag (the drag goes on and drops; Escape cancels the drag first and the menu stays until the next Escape); the model change mid-drag is I1's.
- Final review M11: the long comment lines in `widget.hpp` and `drag_drop.hpp` are reflowed.
- Task 8 minors: the notes residual carries "→ small" (and is now done); the example's status line counts the tree's current folder's assets and the smoke drops an asset on the current folder and checks the count; README says "on Apple, Option copies and Option+Cmd links".
- Re-review ruling 1 (M5 regression): the touch Down of a drag-enabled item view stays unconsumed (an enclosing ScrollArea pans a quick swipe); instead `Context::dragPressed` drops an ancestor drag source when a drag-enabled ItemView between the capturer and it was pressed on a row; new outer-ScrollArea test.
- Re-review ruling 2 (M2 narrowed): protected `virtual bool Widget::cancelPointerGesture()` (default false, may run user code) is asked of the capture holders on an Escape key-down before focus routing; no key event goes to an unfocused widget. TableHeader and GridView's marquee cancel through it.
- Re-review ruling 3: the README's "2b-2 pre-release" release note is removed.
- Re-review ruling 4: `DragResult::screenPos` is `desktopPos`.
- Re-review ruling 5: `DraggedItems` documents that its keys can become empty and that the drag's text is a snapshot from its start.
