# WidgetBox Layer 2b-2: Table, Thumbnail Grid, Drag and Drop Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The rest of the data views and the drag-and-drop framework: a `TableView` with a sticky header and sortable, resizable, movable columns; a virtualized thumbnail `GridView` with marquee selection; one drag-and-drop framework for in-app drags (widgets, view items, between windows of the app) and files or text dropped in from the OS. The `data_views` example becomes an asset-browser composition built only from these blocks.

**Architecture:**
- **Table:** `TableView` is a container holding a `TableHeader` and a `TableBody` (an `ItemView`) as siblings, so the header never sits inside the clipping viewport (notes). Columns are descriptions (`TableColumn`), cells are drawn by the row or placed per-column delegate widgets. Sorting is a view-side permutation of model rows; keys stay model rows.
- **Grid:** `GridView` is an `ItemView` with 2D geometry (cells flowed into as many columns as fit), tile-laid `ViewItem`s and a marquee. `ScrollArea::autoScroll` serves the marquee and drags.
- **Drag and drop:** a Context-wide drag session takes over a pointer once a drag starts. Targets are asked innermost first through `Widget::dragOver` (or a `DropHandler` for composition). A preview follows the pointer in the overlay; Escape cancels. Item views are ready-made sources and targets with drop positions. Optional `PlatformBackend` capabilities let a drag cross into another window; OS drops arrive as `OsDropEvent`s and run the same session.

**Tech Stack:** C++26 mode (common subset), CMake 4.4, Ninja, doctest 2.4.12, SDL 3.4.18. Compilers: GCC 16.2, Clang 23, NDK r30.

**Spec:** `docs/superpowers/specs/2026-10-24-layer2-editor-kit-design.md` (§2 goals 5 and 6 "drag and drop", §6 "2b", §6 "Drag and drop", §6 "Platform capabilities", §8), under `docs/superpowers/specs/2026-10-21-widgetbox-design.md`. **Depends on** `2026-10-24-layer2b-list-tree.md` (2b-1), which must be merged first; its Decisions and Global Constraints apply here unchanged.

## Global Constraints

- Everything in 2b-1's Global Constraints, verbatim: the C++26 subset and the iOS 15 bans (no `std::filesystem`, `std::format`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `expected`), MIT and no new dependency, no OS calls in core (only `src/sdl3/` touches SDL), ASCII public headers (`\u` escapes in `.cpp`), `-Werror`, single-threaded UI with safe removal from any handler, doctest with no `;` in test names, layout units, counted (not timed) performance tests.
- **Android:** only through `cmake -DJOB=android -P tools/ci/run.cmake` or `tools/mobile/android_smoke.sh` (port 5580). Never a bare `adb`; never emulator-5554, emulator-5556 or device 3B15AB00E3K00000. Never push.
- **Theme rules:** each task that adds built-in rules adds them in the same task to `src/core/themes_builtin.cpp` (`addRules`), `examples/theme_switcher/themes/widgets.wbtheme` (same order) and `kBuiltinTriples` in `tests/core/test_theme_file_examples.cpp`. `highlight`, `selected` and `inactive` are 2b-1's (`alpha(primary, 0x33)`, `alpha(primary, 0x66)`, `alpha(textMuted, 0x33)`); `pressMix` as in `addRules`.
- **Layout rule:** new containers use `measureCached`/`arrangeCached`; `measure` and `arrange` run no user code (no model, comparator, delegate, handler or signal); rows are bound from `afterLayout()` or handlers (2b-1's second layout round shows them in the same update); signals are emitted from handlers or `afterLayout()`.
- **Fluent helpers:** every public `Signal` a new widget declares has an `onName` helper returning that class; subclasses re-declare inherited helpers (2b-1 Task 1 rule).
- **Target:** all of 2b-2 lives in `widgetbox::core`: the drag session is routed by core input (`input.cpp`, `focus.cpp`) and the views use core's uninstalled helpers. `widgetbox::editor` stays reserved for the 2c/2d preflight.
- Builds: `build` (GCC, SDL3 off), `build-clang` (Clang, SDL3, examples), `build-text-asan`, `build-asan-sdl3`. ASan runs use `build-text-asan/tests/widgetbox_core_tests -sf="*test_a.cpp"` (the `=` form; the space form silently filters nothing) or `ctest --test-dir build-text-asan -R widgetbox_core_all`.

## Review Focus

1. **A drag's source, target or window goes away mid-drag** (a drop handler removes the target, a `dropped` handler removes the dragged rows, the source view is destroyed, the window under the pointer closes). Nothing dangles, the preview goes, the cursor is restored, `finished` runs only for a live source. Tests: Task 4, "destroying the source during a drag is safe and finished is not called", "a drop handler that removes the target is safe"; Task 5, "removing the source view's rows in dropped is safe"; Task 6, "closing the window under a cross-window drag ends it safely".
2. **A drag that ends nowhere** (Escape, release over nothing, a refused drop, a pointer Cancel). The source learns `Ignore`, no stale preview or cursor. Tests: Task 4, "Escape cancels the drag and finished gets Ignore", "releasing over nothing finishes with Ignore", "the cursor shows NotAllowed over no target and is restored after the drop".
3. **The model changes while a table is sorted.** Rows land in sorted position and the selection stays on the same data. Tests: Task 2, "rows inserted while sorted land in sorted position" and "a sort keeps the selection and current on the same model rows".
4. **Columns wider than the window, or a window narrower than the minimums.** The body scrolls horizontally with the header in step; no column goes below its minimum or negative. Test: Task 1, "a table narrower than its columns scrolls horizontally and no column goes below its min width".
5. **Touch in views that both scroll and drag.** A quick swipe pans, a long press then move drags; a tap still selects. Tests: Task 4, "touch drags start after a long press and a quick swipe pans instead"; Task 5, "a touch long press on a row starts a drag of the selection".

---

## Decisions

- **Sticky header as a sibling** (notes: `childClipRect` clips all children alike). `TableView` is a plain container: `TableHeader` on top, `TableBody` (an `ItemView` scrolling both axes) below, both placed with `arrangeCached`. The header draws its sections itself (no widget per column), offset by the body's horizontal scroll; the body marks the header for repaint whenever its horizontal offset changes. The `TableView` forwards the common selection API; `body()` exposes the rest of `ItemView`.
- **Columns.** `TableColumn` describes title, width (default 120), min width (default 32), resizable, sortable, visible, alignment, the model column it shows, an optional comparator and an optional cell delegate. The columns vector order is the display order. With `setStretchLastColumn(true)` (default) the last visible column widens to fill the viewport; otherwise the content is the sum of the visible widths. Edge hit zone: 4 units each side of a section's right edge (12 for touch); dragging it resizes (clamped at the min width, `columnResized` at the end); a double click on it fits the column to its title and the materialised rows' cells. A press on a section and a horizontal move of more than 4 units drags the column; releasing moves it (`columnMoved`).
- **Cells.** A table row is a `ViewItem` (`"TableRow"`) with one `ViewItem::Cell` per visible column: text and icon drawn by the row (elided, aligned), or a widget made by the column's delegate (a child of the row, placed in the cell's box).
- **Sorting.** A click on a sortable section sorts by it: a new column starts `Ascending`, then it alternates `Descending`/`Ascending`; `setSort(column, SortOrder::Unsorted)` restores model order. The view keeps a stable permutation of model rows. Without a comparator it reads every row's text in that column once and orders it with `naturalLess` (ASCII case-insensitive, digit runs by numeric value, ties by bytes, so it is a strict weak order). Sorting runs in the click handler, `setSort`, or the model signal handler (any model change under a sort re-sorts in full, O(n log n)); never in arrange. Keys stay model rows, so the selection and current row follow their data; the scroll offset is kept.
- **Grid.** `GridView` flows cells (default 96x112, spacing 8, inside the view's padding) into `max(1, floor((width - padding + spacing) / (cell.w + spacing)))` columns, row-major. Tiles: the icon fitted (Contain) in the top square, the text centred and elided below. Left/Right move by one, Up/Down by a row, PageUp/PageDown by the visible rows, Home/End. A mouse or pen press on empty space and a drag draws a marquee (part `marquee`) that selects the cells it touches (Primary at the press adds to the selection), auto-scrolling near the edges. Rubber-band selection in lists and trees stays out of scope.
- **Auto-scroll.** `ScrollArea::autoScroll(windowPoint, dt)` scrolls toward a point within `kAutoScrollMargin` (24) of the viewport's edge (or past it) at up to `kAutoScrollMaxSpeed` (1200 units/s) scaled by the depth, along scrolling axes. The marquee and the drag session call it from a 1/60 s timer while the pointer stays there.
- **Drag and drop: one session at a time, Context-wide.**
  - Starting: a widget with a drag source (`setDragSource(prepare)`), or any widget calling the protected `startDrag(e, data, options)` from `handleEvent`. Mouse and pen start after the press moved more than `kDragThreshold` (4); touch needs a long press: the finger held `kLongPressSeconds` (0.5 s) within 8 units, then moved (a quick swipe pans). The capturer gets `PointerAction::Cancel` (never a click); the session owns the pointer until it ends; hover is cleared and tooltips hide.
  - Targets: each Move hit-tests and asks the hit widget, then its ancestors, `dragOver(e)` until one answers an allowed action; that widget is the target (the previous one gets `dragLeave()`). `Widget`'s default hooks call its `DropHandler`, so plain widgets accept drops without subclassing.
  - Actions: the source allows a set (`DropAction` bits, default Copy | Move); the proposal is Move, Copy while Primary is held (or when Move is not allowed), Link with Primary+Shift when allowed. A key event that changes the modifiers re-asks the target at the last position.
  - Ending: Up drops on the target (`drop(e, action)`, true when accepted); `finished(action)` runs with the action, or `Ignore` when cancelled, refused or released over nothing, and only while the source lives. Escape (key-down, no repeat, any window) and pointer Cancel cancel. A destroyed target is forgotten (`ScopedConnection`), a destroyed source reads as null.
  - Feedback: a `DragPreview` (overlay child, not hit-test visible) 12 right and 16 below the pointer shows the label and icon, tagged `refused` while nothing accepts; the cursor is `Arrow` over an accepting target and the new `Cursor::NotAllowed` elsewhere, and the hovered widget's cursor returns at the end.
  - Data: `DragData` holds text by format (`text/plain` is `kTextFormat`), in-app values by format (`std::any`), and files (`kFilesFormat`). Item views carry `kItemsFormat` (`DraggedItems`).
- **Item views as sources and targets.** `setDragEnabled(true)`: a press on a selected (or just selected) row and a drag carries all selected keys in view order, with `text/plain` holding their column-0 texts one per line and the preview showing the first text plus " (+N)"; `dragStarting` lets the host add formats or change the options. `setDropEnabled(true)`: the pointer's top quarter of a row is "between, before it", the bottom quarter "between, after it", the middle half "on the item" when `setDropOnItems(true)` (default for TreeView and GridView), else the halves split between before and after; below the last row is "between, at the end". A tree gives the parent and child index (after an expanded parent: its first child). A grid uses the left and right halves of a cell. The drop filter decides the action (default: this view's own items as a Move, nothing else; a tree refuses a drop into a dragged item's own subtree). The view draws the indicator (part `dropIndicator`: a 2-unit line, or the item's outline) and emits `dropped`; the host changes the model.
- **Between windows** (design §6 "Drag and drop"). `PlatformBackend` gains two optional queries, `windowOrigin(WindowId)` and `windowAt(Vec2)` in screen logical units, returning `nullopt` by default. When both answer, a drag whose pointer is over another window of the same Context targets that window (local coordinates, preview moved into its overlay); the drop runs there. `wb::sdl3::Platform` implements them with `SDL_GetWindowPosition`, preferring the keyboard-focused window among those containing the point; on Wayland (`SDL_GetCurrentVideoDriver()` is `"wayland"`) both return `nullopt`, so drags stay in their window (2c's degraded Wayland mode). 2c extends this capability set for tear-off; embedded hosts without it keep in-window drags.
- **Files and text from the OS** (design: SDL's drop events). `Event` gains `OsDropEvent {OsDropAction action; Vec2 pos; std::string data;}` with `Begin, Move, File, Text, Complete`. `Begin` starts an OS session (source null, allowed Copy, `DragEvent::fromOs` true, empty data: SDL names the files only at the drop), `Move` asks targets, `File`/`Text` fill the data, `Complete` drops at its position and ends. An OS drop during an in-app drag is ignored. Dragging out to other apps is not in Layer 2 (design). **Release note:** code that `std::visit`s an `Event` exhaustively must handle `OsDropEvent`.
- **Target:** `widgetbox::core` (Global Constraints).
- **Out of scope, recorded:** dragging out to other apps (design: not Layer 2); a borderless OS preview window that follows the cursor outside every window (2c platform capabilities); list and tree rubber-band selection; tree connector lines; frozen (pinned) columns and column header context menus (a host can attach one with `setContextMenu` on the header).

---

## File Structure

```
include/widgetbox/backend.hpp       Cursor::NotAllowed; windowOrigin, windowAt
include/widgetbox/event.hpp         OsDropAction, OsDropEvent, Event variant
include/widgetbox/widget.hpp        Role additions; setDragSource, setDropHandler; dragOver/dragLeave/drop; startDrag
include/widgetbox/context.hpp       dragActive, cancelDrag; drag session state
include/widgetbox/scroll_area.hpp   autoScroll, kAutoScrollMargin, kAutoScrollMaxSpeed
include/widgetbox/item_view.hpp     ViewItem::Cell and tile layout; drag and drop API
include/widgetbox/table_view.hpp    (new) SortOrder, TableColumn, naturalLess, TableHeader, TableBody, TableView
include/widgetbox/grid_view.hpp     (new) GridView
include/widgetbox/drag_drop.hpp     (new) DropAction, DragData, DragEvent, DragOptions, DropHandler, kItemsFormat,
                                    DraggedItems, DropPosition
include/widgetbox/widgetbox.hpp     includes the new headers
src/core/table_view.cpp, table_header.cpp, grid_view.cpp, drag_drop.cpp   (new)
src/core/item_view.cpp, list_view.cpp, tree_view.cpp, input.cpp, focus.cpp, widget.cpp, context.cpp,
  scroll_area.cpp, themes_builtin.cpp
src/sdl3/events.cpp, platform.cpp, include/widgetbox/sdl3.hpp
CMakeLists.txt, examples/data_views/main.cpp, examples/theme_switcher/themes/widgets.wbtheme
tests/core/test_support.hpp (FakePlatform origins), test_table_view.cpp, test_table_sort.cpp, test_grid_view.cpp,
  test_drag_drop.cpp, test_item_view_drag.cpp (new), test_scroll_area.cpp, test_theme_file_examples.cpp
tests/sdl3/test_events.cpp, tests/sdl3/test_platform.cpp
README.md, docs/guides/theming.md, docs/superpowers/notes/2026-10-21-layer1a-followups.md
```

---

### Task 1: TableView with a sticky header, resizable columns and cells

**Files:**
- Create: `include/widgetbox/table_view.hpp`, `src/core/table_view.cpp`, `src/core/table_header.cpp`, `tests/core/test_table_view.cpp`
- Modify: `include/widgetbox/item_view.hpp`, `src/core/item_view.cpp` (`ViewItem::Cell`), `include/widgetbox/widget.hpp` (Role), `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: 2b-1 `ItemView` (protected hooks, `itemsInserted` etc., selection API), `ListModel`, `ItemDelegate`, `refreshCursor`, `clicks`.
- Produces (widget.hpp): `Role` appends `TableView, TableHeader, GridView`.
- Produces (item_view.hpp): `struct ViewItem::Cell { std::string text; std::optional<Icon> icon; float x = 0, w = 0; Align align = Align::Start; Widget* widget = nullptr; };` (`x` relative to the row's left edge) `ViewItem& setCells(std::vector<Cell>)`, `std::span<const Cell> cells() const`. With cells, the row draws each text cell clipped to its box and arranges each cell widget in its box.
- Produces (table_view.hpp):
  - `enum class SortOrder { Unsorted, Ascending, Descending };`
  - `struct TableColumn { std::string title; float width = 120, minWidth = 32; bool resizable = true, sortable = true, visible = true; Align align = Align::Start; std::size_t modelColumn = static_cast<std::size_t>(-1); std::function<bool(std::size_t, std::size_t)> less; ItemDelegate delegate; };` (`modelColumn` npos: its index when first added)
  - `class TableHeader : public Widget`: typeName `"TableHeader"`, `Role::TableHeader`, `styleParts()` `{"section", "sortArrow"}`; `Rect sectionRect(std::size_t displayIndex) const` (window units, after the body's horizontal scroll); `static constexpr float kEdgeZone = 4, kTouchEdgeZone = 12;`. A section's look is `theme().resolve("TableHeader", tag(), state, "section")` per section state (Hovered, Pressed, Checked for the sorted column), cached per theme generation.
  - `class TableBody : public ItemView`: typeName `"TableBody"`, `Role::TableView`, rows `"TableRow"`, scrolls both axes; `keyAt` maps through the sort permutation (Task 2; identity here).
  - `class TableView : public Widget`: `TableView();` `TableView& setModel(std::shared_ptr<ListModel>)`, `ListModel* model() const`, `TableView& setColumns(std::vector<TableColumn>)`, `TableView& addColumn(TableColumn)`, `std::size_t columnCount() const`, `const TableColumn& column(std::size_t) const`, `TableView& setColumnWidth(std::size_t, float)` (clamped to the min width), `TableView& setColumnVisible(std::size_t, bool)`, `TableView& moveColumn(std::size_t from, std::size_t to)`, `TableView& fitColumn(std::size_t)`, `TableView& setStretchLastColumn(bool)`, `TableHeader& header()`, `TableBody& body()`; forwards `setSelectionMode`, `selection`, `current`, `onSelectionChanged`, `onCurrentChanged`, `onActivated`. `Signal<std::size_t> columnResized; Signal<std::size_t, std::size_t> columnMoved;` with `onColumnResized`, `onColumnMoved`. typeName `"TableView"`, `Role::Generic`.
- Built-in rules (and widgets.wbtheme, triples `{"TableHeader", "", ""}`, `{"TableHeader", "", "section"}`, `{"TableHeader", "", "sortArrow"}`, `{"TableBody", "", ""}`, `{"TableRow", "", ""}`, `{"TableRow", "inactive", ""}`):
  - `TableHeader {background surface, foreground textMuted, border border, borderWidth 1}` (a bottom line)
  - `TableHeader::section {foreground textMuted, border border, borderWidth 1, padding {itemPadX, itemPadY, itemPadX, itemPadY}}` (a 1-unit right separator); `TableHeader::section:hover {background highlight}`; `TableHeader::section:pressed {backgroundMix pressMix}`; `TableHeader::section:checked {foreground text}`
  - `TableHeader::sortArrow {foreground textMuted}`
  - `TableBody {background surface, focusRing none}`; `TableRow` like `ListRow` (hover, checked, `inactive` checked)

- [ ] **Step 1: Write the failing tests** (`test_table_view.cpp`; window 400x200; a 3-column model of 100000 rows, `"r{row}c{col}"`; columns 100, 120, 80; stretch off unless noted):
  - "the header is a sibling of the body and stays put when the body scrolls": `header().parent() == &table`, `body().parent() == &table`; after a vertical scroll `header().bounds().y` is unchanged.
  - "a horizontal scroll moves the header sections with the cells": body offset x 50: `sectionRect(0).x == table.bounds().x - 50` and row 0's first cell starts there too.
  - "cells show each column's model text at the column's x".
  - "dragging a section edge resizes the column and clamps to its min width": `columnResized(0)` once, at the release.
  - "the cursor is ResizeH over a section edge and Arrow elsewhere".
  - "a double click on an edge fits the column": width = the widest of the title and the materialised cells' text widths plus the section padding.
  - "the last column stretches to the viewport", and with stretch off the content width is 300.
  - "a table narrower than its columns scrolls horizontally and no column goes below its min width".
  - "hidden columns take no space"; "moveColumn reorders sections and cells and emits columnMoved".
  - "a per-column delegate places its widget in the cell": a Checkbox column; the checkbox's bounds lie in the cell box.
  - "a 100000-row table binds only visible rows when scrolling": one-row scroll steps call `text` at most 3 times per visible column.
  - "removing the table while resizing a column is safe" (ASan).
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `widgetbox/table_view.hpp`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "table|theme" --output-on-failure`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_table_view.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): TableView with a sticky header, resizable, hideable and movable columns and per-column cells`

---

### Task 2: Table sorting and header column dragging

**Files:**
- Modify: `include/widgetbox/table_view.hpp`, `src/core/table_view.cpp`, `src/core/table_header.cpp`
- Test: `tests/core/test_table_sort.cpp` (new)

**Interfaces:**
- Consumes: Task 1.
- Produces (table_view.hpp): `bool naturalLess(std::string_view a, std::string_view b);` `TableView& setSort(std::size_t column, SortOrder)`, `std::optional<std::size_t> sortColumn() const`, `SortOrder sortOrder() const`, `TableView& setSortingEnabled(bool)` (default true), `Signal<std::size_t, SortOrder> sortChanged;` with `onSortChanged`. `TableBody::keyAt(i)` is the permutation's model row; `indexOfKey` uses the inverse permutation. Header section drag (Decisions) emits `columnMoved` on release.

- [ ] **Step 1: Write the failing tests** (`test_table_sort.cpp`):
  - "naturalLess orders digit runs by value and ignores ASCII case": `file2 < file10`, `File3 < file4`, `a01 < a1` (ties broken by bytes), and irreflexive on a sample of 200 random strings with transitivity checked on all triples of 20.
  - "clicking a header sorts ascending then descending": first visible row after each click; `sortChanged(1, Ascending)` then `(1, Descending)`.
  - "a column's less comparator is used".
  - "sorting 100000 rows reads each row's text once": `text` calls equal 100000 during the click.
  - "a sort keeps the selection and current on the same model rows".
  - "rows inserted while sorted land in sorted position"; "rows removed while sorted leave the order intact".
  - "SortOrder Unsorted restores model order"; "an unsortable column ignores clicks"; "setSortingEnabled(false) ignores clicks".
  - "dragging a section past its neighbour moves the column": `columnMoved(0, 1)` at the release; a press and release without moving sorts instead.
  - "removing the table from a sortChanged handler is safe" (ASan).
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `wb::naturalLess`.
- [ ] **Step 3: Implement** as specified (the sort arrow part is drawn at the sorted section's right, up for ascending).
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "table|natural|sort" --output-on-failure`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_table_sort.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): table sorting by natural order or comparators, keeping selection on model rows; header column dragging`

---

### Task 3: GridView, marquee selection and auto-scroll

**Files:**
- Create: `include/widgetbox/grid_view.hpp`, `src/core/grid_view.cpp`, `tests/core/test_grid_view.cpp`
- Modify: `include/widgetbox/scroll_area.hpp`, `src/core/scroll_area.cpp` (`autoScroll`), `include/widgetbox/item_view.hpp`, `src/core/item_view.cpp` (tile layout), `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`
- Test: `tests/core/test_scroll_area.cpp`

**Interfaces:**
- Consumes: 2b-1 `ItemView` (`contentExtent`, `itemBox`, `visibleRange`, `handleItemKey`, `keysAreIndices`), `ListModel`.
- Produces (scroll_area.hpp): `static constexpr float kAutoScrollMargin = 24, kAutoScrollMaxSpeed = 1200;` `bool autoScroll(Vec2 windowPoint, float dtSeconds)`: scrolls along each scrolling axis by `kAutoScrollMaxSpeed * dt * min(1, depth / kAutoScrollMargin)` toward the edge the point is within the margin of (or past); returns whether the offset changed.
- Produces (item_view.hpp): `ViewItem` tile layout (set by GridView): the icon fitted in the top square (cell width minus padding), the text below, centred, one elided line.
- Produces (grid_view.hpp): `class GridView : public ItemView`: `GridView();` `GridView& setModel(std::shared_ptr<ListModel>)`, `ListModel* model() const`, `GridView& setCellSize(Size)` (default `{96, 112}`; keeps the current cell shown), `Size cellSize() const`, `GridView& setSpacing(float)` (default 8), `std::size_t columns() const` (as of the last layout), `std::optional<Rect> marquee() const`. typeName `"GridView"`, `Role::GridView`, items `"GridCell"`, `styleParts()` `{"thumb", "marquee"}`.
- Built-in rules (and widgets.wbtheme, triples `{"GridView", "", ""}`, `{"GridView", "", "marquee"}`, `{"GridCell", "", ""}`, `{"GridCell", "inactive", ""}`):
  - `GridView {background surface, focusRing none, padding all(8)}`
  - `GridView::marquee {background highlight, border primary, borderWidth 1}`
  - `GridCell {background transparent, foreground text, radius radiusMd, padding all(6), focusRing {palette.focusRing, 2, -2}, transitionSeconds}`; `GridCell:hover {background highlight}`; `GridCell:checked {background selected}`; `GridCell.inactive:checked {background inactive}`

- [ ] **Step 1: Write the failing tests** (`test_grid_view.cpp`; window 400x300):
  - "cells flow into as many columns as fit": `columns() == 3`; cell 4's box is row 1, column 1: `x == bounds.x + 8 + 104`, `y == bounds.y + 8 + 120`.
  - "a narrower window reflows the cells".
  - "a 100000-cell grid materialises only visible cells" (children bounded by visible rows plus overscan, times columns).
  - "Left and Right move by one, Up and Down by a row"; "PageDown moves by the visible rows".
  - "setCellSize changes the columns and keeps the current cell visible".
  - "a cell shows its icon fitted in the top square and its text below".
  - "a marquee over empty space selects the cells it touches"; "Primary marquee adds to the selection"; "a marquee past the bottom edge auto-scrolls".
  - test_scroll_area: "autoScroll scrolls toward a point near the edge at a speed growing with depth": 12 units inside the bottom edge, `dt` 0.1: offset rises by 60; at the centre it does not move.
  - "removing the grid during a marquee is safe" (ASan).
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `widgetbox/grid_view.hpp`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "grid|scroll|theme" --output-on-failure`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_grid_view.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): virtualized thumbnail GridView with 2D keys and marquee selection; ScrollArea auto-scroll`

---

### Task 4: The drag-and-drop framework

**Files:**
- Create: `include/widgetbox/drag_drop.hpp`, `src/core/drag_drop.cpp`, `tests/core/test_drag_drop.cpp`
- Modify: `include/widgetbox/widget.hpp`, `src/core/widget.cpp`, `include/widgetbox/context.hpp`, `src/core/context.cpp`, `src/core/input.cpp` (the session owns its pointer), `src/core/focus.cpp` (Escape, modifier re-ask), `include/widgetbox/backend.hpp` (`Cursor::NotAllowed`), `src/sdl3/platform.cpp` (its system cursor), `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Task 3 (`autoScroll`), 2b-1 (`PointerEvent::mods`), Context timers.
- Produces (drag_drop.hpp):
  - `enum class DropAction : std::uint8_t { Ignore = 0, Copy = 1, Move = 2, Link = 4 };` `constexpr std::uint8_t operator|(DropAction, DropAction);`
  - `inline constexpr std::string_view kTextFormat = "text/plain", kFilesFormat = "files";`
  - `class DragData`: `DragData& setText(std::string format, std::string text)`, `std::optional<std::string_view> text(std::string_view format) const`, `template <class T> DragData& setValue(std::string format, T value)` (stored as `std::any`), `template <class T> const T* value(std::string_view format) const`, `DragData& addFile(std::string path)` (also marks `kFilesFormat`), `std::span<const std::string> files() const`, `bool has(std::string_view format) const`, `std::vector<std::string> formats() const`.
  - `struct DragEvent { Vec2 pos; const DragData& data; Widget* source; std::uint8_t allowed; DropAction proposed; PointerType pointerType; Modifiers mods; bool fromOs = false; };`
  - `struct DragOptions { std::uint8_t allowed = DropAction::Copy | DropAction::Move; std::string label; std::optional<Icon> icon; std::function<void(DropAction)> finished; };`
  - `struct DropHandler { std::function<DropAction(const DragEvent&)> over; std::function<void()> leave; std::function<bool(const DragEvent&, DropAction)> drop; };`
  - `inline constexpr float kDragThreshold = 4; inline constexpr double kLongPressSeconds = 0.5; inline constexpr float kLongPressSlop = 8;`
- Produces (widget.hpp):
  - public: `Widget& setDragSource(std::function<bool(DragData&, DragOptions&)> prepare)` (null clears), `Widget& setDropHandler(DropHandler)` (all empty clears).
  - protected: `virtual DropAction dragOver(const DragEvent&)` (default: the handler's `over`, else Ignore), `virtual void dragLeave()`, `virtual bool drop(const DragEvent&, DropAction)`, `bool startDrag(const PointerEvent& e, DragData data, DragOptions o = {})` (from `handleEvent` while `e`'s pointer is captured by this widget or a descendant; false otherwise, or while a drag is active).
- Produces (context.hpp): `bool Context::dragActive() const`, `void Context::cancelDrag()`; the session (source, its `ScopedConnection`, pointer key, window, data, options, target with its `ScopedConnection`, preview, auto-scroll timer) is private Context state.
- Produces (backend.hpp): `PlatformBackend::Cursor` appends `NotAllowed`.
- Produces: `DragPreview` (internal overlay widget, typeName `"DragPreview"`, not hit-test visible). Built-in rules (and widgets.wbtheme, triples `{"DragPreview", "", ""}`, `{"DragPreview", "refused", ""}`): `DragPreview {background surfaceRaised, foreground text, border border, borderWidth 1, radius radiusSm, padding {itemPadX, itemPadY, itemPadX, itemPadY}, shadow elevation2}`; `DragPreview.refused {foreground textMuted}`.

- [ ] **Step 1: Write the failing tests** (`test_drag_drop.cpp`; panel A is a source with text "hello", panel B a drop handler accepting Copy and Move):
  - "a drag source starts after the threshold and the target receives over and drop": a 3-unit Move starts nothing; a 10-unit Move gives `dragActive()`; over B `over` sees `text(kTextFormat) == "hello"`; the release on B drops with Move and `finished(Move)`.
  - "Primary held proposes Copy and Primary+Shift Link when allowed".
  - "the innermost accepting widget is the target and leave fires when it changes".
  - "Escape cancels the drag and finished gets Ignore"; "releasing over nothing finishes with Ignore"; "a refused drop finishes with Ignore"; "a pointer Cancel cancels".
  - "the source no longer gets the pointer once the drag starts": it got Cancel and never `activate()`.
  - "the preview follows the pointer with the label and is tagged refused over no target"; it is gone after the drop.
  - "the cursor shows NotAllowed over no target and is restored after the drop" (FakePlatform cursor).
  - "a drag near a scroll area edge auto-scrolls it".
  - "touch drags start after a long press and a quick swipe pans instead": inside a ScrollArea, a 20-unit touch Move at once pans; Down, `update(0.6)`, then a 20-unit Move drags.
  - "a modifier change during a drag re-asks the target".
  - "startDrag from a subclass hands the pointer to the session".
  - "destroying the source during a drag is safe and finished is not called" (ASan); "destroying the target during a drag is safe" (ASan); "a drop handler that removes the target is safe" (ASan).
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `widgetbox/drag_drop.hpp`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places and the SDL cursor mapping.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "drag|drop|input|theme" --output-on-failure`, the whole suite, `ctest --test-dir build-clang`, `build-text-asan/tests/widgetbox_core_tests -sf="*test_drag_drop.cpp,*test_input.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): drag-and-drop framework: drag sources, drop handlers, preview, cursor, cancel and auto-scroll`

---

### Task 5: Drag and drop in the item views

**Files:**
- Modify: `include/widgetbox/drag_drop.hpp`, `include/widgetbox/item_view.hpp`, `src/core/item_view.cpp`, `src/core/tree_view.cpp`, `src/core/grid_view.cpp`, `src/core/table_view.cpp`, `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`
- Test: `tests/core/test_item_view_drag.cpp` (new)

**Interfaces:**
- Consumes: Task 4 (`startDrag`, `dragOver`, `drop`, `DragData`), Tasks 1-3, 2b-1 views.
- Produces (drag_drop.hpp): `inline constexpr std::string_view kItemsFormat = "widgetbox/items";` `struct DraggedItems { const Widget* view; std::vector<ItemKey> keys; };` `struct DropPosition { enum class Kind { Between, OnItem }; Kind kind = Kind::Between; ItemKey parent = kRootItem; std::size_t index = 0; ItemKey item = kRootItem; };` (`index` is a view index for lists, grids and tables; a child index under `parent` for trees)
- Produces (item_view.hpp, `ItemView`): `ItemView& setDragEnabled(bool)` (default false), `ItemView& setDropEnabled(bool)` (default false), `ItemView& setDropOnItems(bool)` (default false; TreeView and GridView true), `ItemView& setDropFilter(std::function<DropAction(const DragEvent&, const DropPosition&)>)`, `std::optional<DropPosition> dropIndicator() const`; `Signal<const std::vector<ItemKey>&, DragData&, DragOptions&> dragStarting; Signal<const DragEvent&, const DropPosition&, DropAction> dropped;` with `onDragStarting`, `onDropped`. Each view's `styleParts()` appends `"dropIndicator"`.
- Built-in rules (and widgets.wbtheme, triples `{"ListView", "", "dropIndicator"}`, `{"TreeView", "", "dropIndicator"}`, `{"GridView", "", "dropIndicator"}`, `{"TableBody", "", "dropIndicator"}`): `<View>::dropIndicator {background primary, border primary, borderWidth 2}` for each.

- [ ] **Step 1: Write the failing tests** (`test_item_view_drag.cpp`):
  - "dragging selected rows carries their keys and text": rows 2-4 selected, a drag from row 3: `DraggedItems::keys == {2, 3, 4}`, text `"Row 2\nRow 3\nRow 4"`, preview label `"Row 2 (+2)"`.
  - "dropping between rows reports the insertion index": the top quarter of row 5 gives Between 5, the bottom quarter Between 6, below the last row Between `count()`; with `setDropOnItems(true)` the middle gives OnItem 5.
  - "a tree reports the parent and child index, and OnItem in the middle": after an expanded parent's row its first child.
  - "a tree refuses a drop into a dragged item's own subtree".
  - "a grid reports the index before or after a cell and OnItem in the middle".
  - "the drop indicator follows the position and clears on leave".
  - "the default filter accepts only this view's items as a move".
  - "dragStarting may add formats and change the label".
  - "a filter lets a list drop onto a tree and dropped fires there".
  - "a touch long press on a row starts a drag of the selection".
  - "a drag near the bottom edge auto-scrolls the list".
  - "removing the source view's rows in dropped is safe" (ASan).
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `ItemView::setDragEnabled`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "drag|drop|list|tree|grid|table|theme" --output-on-failure`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_item_view_drag.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): item views as drag sources and drop targets with drop positions, indicators and filters`

---

### Task 6: Drags between windows and drops from the OS

**Files:**
- Modify: `include/widgetbox/backend.hpp`, `include/widgetbox/event.hpp`, `src/core/drag_drop.cpp`, `src/core/input.cpp`, `src/core/context.cpp`, `include/widgetbox/sdl3.hpp`, `src/sdl3/platform.cpp`, `src/sdl3/events.cpp`, `tests/core/test_support.hpp` (FakePlatform)
- Test: `tests/core/test_drag_drop.cpp`, `tests/sdl3/test_events.cpp`, `tests/sdl3/test_platform.cpp`

**Interfaces:**
- Consumes: Task 4's session.
- Produces (backend.hpp): `virtual std::optional<Vec2> PlatformBackend::windowOrigin(WindowId)` (the window's content top-left in screen logical units) and `virtual std::optional<WindowId> PlatformBackend::windowAt(Vec2 screenLogical)` (the window of this platform under the point); both default to `std::nullopt`. An unknown id returns `nullopt`.
- Produces (event.hpp): `enum class OsDropAction { Begin, Move, File, Text, Complete };` `struct OsDropEvent { OsDropAction action; Vec2 pos; std::string data; };` appended to `Event`.
- Produces (sdl3): `Platform::windowOrigin`/`windowAt` per Decisions; `translateEvent` maps `SDL_EVENT_DROP_BEGIN`, `_POSITION`, `_FILE`, `_TEXT`, `_COMPLETE` (positions scaled like mouse positions, a null `data` as `""`).
- FakePlatform: `std::map<WindowId, Vec2> origins;` and `std::map<WindowId, Size> sizes;` answer both queries (`windowAt` returns the first window whose origin-and-size rect holds the point).

- [ ] **Step 1: Write the failing tests:**
  - test_drag_drop: "a drag crosses into another window when the platform reports window positions": window 1 at (0, 0) and window 2 at (500, 0), each 400x300; a drag from window 1 moved to x 520 drops on window 2's target at local x 20; the preview is in window 2's overlay.
  - "without window positions a drag stays in its window".
  - "closing the window under a cross-window drag ends it safely" (ASan): `finished(Ignore)`.
  - "an OS file drop reaches the target under the pointer with the files": Begin, Move, two Files, Complete: `files() == {"a.png", "b.png"}`, `fromOs`, `source == nullptr`, action Copy.
  - "an OS text drop sets text/plain"; "an OS drop over nothing is ignored"; "an OS drop during an in-app drag is ignored".
  - test_events: "sdl3: drop events become OsDropEvents" (each type, with scaled positions).
  - test_platform: "sdl3: windowOrigin follows SDL_SetWindowPosition and windowAt finds that window" (offscreen driver); "sdl3: an unknown window has no origin".
- [ ] **Step 2: Run them to verify they fail.** Compile error: no `wb::OsDropEvent`.
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `ctest --test-dir build -R "drag|drop" --output-on-failure`, `ctest --test-dir build-clang --output-on-failure` (sdl3 tests), `ctest --test-dir build-asan-sdl3 -R "sdl3: "`, `build-text-asan/tests/widgetbox_core_tests -sf="*test_drag_drop.cpp"`.
- [ ] **Step 5: Commit.** `feat: drags between windows where the platform reports window positions; files and text dropped from the OS`

---

### Task 7: The asset-browser example, docs, dispositions, CI

**Files:**
- Modify: `examples/data_views/main.cpp`, `README.md`, `docs/guides/theming.md`, `docs/superpowers/notes/2026-10-21-layer1a-followups.md`

**Interfaces:**
- Consumes: everything above; no new library API (a missing one is a gap in an earlier task: fix it there).
- The example becomes a composition of building blocks (nothing in the library knows about assets): a horizontal Splitter of a folder TreeView (drops of items onto a folder move them in the host's data) and a right pane with a Toolbar (a Dropdown "Grid / Details", a Slider for the cell size) over either a `GridView` or a `TableView` (Name, Type, Size columns; Size sorted by a numeric `less`) of 100 000 generated assets, whose 16 procedural 64x64 RGBA thumbnails are made with `Context::createTexture` (`Icon::monochrome = false`); an "Inspector" Panel with a field that accepts `kItemsFormat` drags (shows the asset name) and OS file drops (shows the paths). 2b-1's list and tree checks stay.
- The smoke run (`WIDGETBOX_APP_SMOKE_ITERATIONS=3`) adds queued real input: Details view, a click on the Size header sorts (the first row is the smallest), a drag of the Name edge widens it, the Grid view, a marquee over the first cells selects them, a drag of a grid cell (Down, three Moves, Up) onto the inspector field sets its text, Escape mid-drag cancels a second drag, an `OsDropEvent` sequence over the field shows the path, a tree row dragged between two others reorders the folders.

- [ ] **Step 1: Extend the example and its smoke checks.** `ctest --test-dir build-clang -R example_data_views` fails until they pass.
- [ ] **Step 2: Implement** them.
- [ ] **Step 3: Update the docs and the notes.** README: the Layer 2b-2 widgets and services, and the release note that `Event` gained `OsDropEvent`. theming.md section 2's parts table: TableHeader (`section`, `sortArrow`), TableBody, TableRow, GridView (`marquee`), GridCell, the `dropIndicator` parts, DragPreview (`refused`). Notes: update the 2b rows of the 2b-1 table in place (sticky header now done) and add a "From Layer 2b-2" section for anything new. Duplicate no row.
- [ ] **Step 4: Verify.** `grep -nE '(->|\.)(measure|arrange)\(' src/core/*.cpp`: the table, header, body and grid appear only through the cached forms. Then `ctest --test-dir build --output-on-failure`, `ctest --test-dir build-clang`, `ctest --test-dir build-text-asan`, `ctest --test-dir build-asan-sdl3`, `cmake -DJOB=default -P tools/ci/run.cmake`, `cmake -DJOB=tsan -P tools/ci/run.cmake`, `cmake -DJOB=android -P tools/ci/run.cmake` (the mobile smoke, with 2b-1's list swipe, still passes; the only device step).
- [ ] **Step 5: Commit.** `feat(examples): asset-browser composition of tree, grid, table and drag and drop; docs and dispositions for Layer 2b`

---

## Disposition (2b scope)

| Scope item | Where |
|---|---|
| Virtualization core | 2b-1 Tasks 5, 7 |
| Tree view | 2b-1 Task 9 |
| List | 2b-1 Tasks 7-8 |
| Table with sortable, resizable columns | 2b-2 Tasks 1-2 |
| Thumbnail grid | 2b-2 Task 3 |
| Drag-and-drop framework: in-app, view items, between windows, OS files in | 2b-2 Tasks 4-6 |
| Dragging out to other apps | Not in Layer 2 (design §6) |
| Sticky table header as a sibling of the viewport (notes, From Layer 2a) | 2b-2 Task 1 |
| Performance: 100k-row tree and table scrolling (design §8) | 2b-1 Tasks 7, 9; 2b-2 Tasks 1-2 (counted) |
| A borderless OS preview window outside every window | 2c (platform capabilities) |
| List and tree rubber-band selection, frozen columns, tree connector lines | Out of scope (Decisions) |

---

## Revision log

None yet. Preflight rulings (`.superpowers/sdd/2026-10-24-layer2b2-table-grid-dnd/preflight.md`) and final-review fixes are recorded here as they are applied, in the 2a plans' form ("P1: what changed (where)").

- Controller ruling (2b-1 Task 6): enumerators named `None` collide with the X11 `None` macro (tests/core/test_hostile_macros.cpp); renamed `SortOrder::Unsorted` and `DropAction::Ignore`, following draw.hpp's `Invalid`.
- Controller ruling (2b-1 Task 8): forwarded `onCurrentChanged` takes `std::optional<ItemKey>` (nullopt when there is no current row).
