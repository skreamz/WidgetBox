# Gap batch 9b: item views and layout leftovers — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** close gaps 11, 27 and 33, add main-axis alignment and stable table column ids, then move the examples onto them.

**Architecture:** moves, editing and row heights go into `ItemView`, the base that ListView, TreeView, TableBody and GridView share. A move remaps the keys the view remembers, then takes the existing `itemsReordered` path. The editor is one overlay `TextField` per view. Row heights sit in one height index behind the existing `contentExtent` / `itemBox` / `visibleRange` virtuals; uniform rows never touch it. Small independent tasks first, measured rows last among the library tasks, examples at the end.

**Tech Stack:** C++26, doctest, CMake/Ninja, the existing WidgetBox core.

**Spec:** `docs/superpowers/specs/2026-12-25-gaps-b9b-item-views-design.md`

## Global Constraints

- **Additive and opt-in.** Existing tests pass unchanged, except where the spec's Compatibility section requires an update (a focused row widget follows its data through a sort or a tree move). Each such edit is named in the task's report.
- **Defaults keep today's behaviour:** `setEditable(false)`, `setEditOnDoubleClick(false)`, `canEdit` false, `RowSizing::Uniform`, `MainAlign::Start`, `TableColumn::id` empty.
- **Uniform rows keep their arithmetic and cost:** no per-row storage, no allocation while scrolling, no change to positions.
- **New enum values and struct fields go at the end**, so positional and designated initialisers still compile.
- **Exact names from the spec:** `ListModel::rowsMoved` (first, count, to; `to` counted after the rows left), `StringListModel::move`, `canEdit`, `commitEdit`, `setEditable`, `setEditOnDoubleClick`, `beginEdit`, `editStarted`, `editEnded`, `setRowHeights`, `refreshRowHeights`, `RowSizing { Uniform, Measured }`, `setRowSizing`, `MainAlign { Start, Center, End, SpaceBetween }`, `setMainAlign`, `TableColumn::id`, `columnIndex`, `TableLayoutState`, `layoutState`, `restoreLayoutState`.
- **User code** (models, delegates, `setRowHeights`' function, signal handlers) never runs from measure, arrange or paint. Any handler may destroy the view, change the model or start another edit.
- **No real system access.** No test reaches the session bus, the accessibility bus, the real display or an audio device.
- **CI traps:**
  - no int-to-float conversion without a cast (clang `-Wimplicit-int-float-conversion`, MSVC C4244);
  - no `std::map::at` with string_view; no range-for over a member of a temporary;
  - `if constexpr` for constant conditions (MSVC C4127); no `[[gnu::...]]` attributes;
  - no ';' in a doctest test name;
  - no new virtual overload of an existing virtual name (clang `-Woverloaded-virtual`): new virtuals get new names;
  - a test subclass that adds fields to a widget whose plain form the same file also creates marks its overrides `WB_TEST_NOINLINE`, as `tests/core/test_hud.cpp` does;
  - float checks far from the origin use an absolute tolerance (`std::abs(a - b) < 0.01f`), not `Approx`;
  - **a test that presses Ctrl shortcuts calls `ctx.setAppleModifiers(false)` in its fixture** (on an Apple build Primary is Cmd);
  - zero-allocation checks must hold with MSVC's 1.5x vector growth: warm up first, then count.
- **Documentation.**
  - Each public addition gets a doc comment; the docs gate (`widgetbox_docs_check`) stays clean. ItemView's class comment stops calling variable heights out of scope, and so does README.md:228.
  - Guides: `docs/guides/layout.md` (main-axis alignment), `docs/guides/editing-widgets.md` (editing in place, row heights, moving rows, column ids), `docs/guides/accessibility.md` (SetText on cells), `docs/guides/theming.md` (the editor's part or type name).
  - The release-notes list in `docs/superpowers/notes/2026-12-20-v1-gap-audit.md` gets the spec's Compatibility items and "apps that mirror a ListModel must handle rowsMoved".
  - Internal friends in public headers sit inside `/// @cond WB_INTERNAL` … `/// @endcond`.
- **Commands.**
  - Build: `cmake --build build-gcc -j10`, then check its output for errors before running tests (a failed build leaves stale test binaries that pass).
  - Tests: `ctest --test-dir build-gcc -R '<pattern>' --output-on-failure` (test names are doctest case names).
  - Test files in `tests/core/` are globbed. New library sources go into the root `CMakeLists.txt` list in alphabetical place.
- **Examples.** No helper or workaround for anything this batch adds. Each example's own `--exit` checks move to the new API.

## Review Focus

1. **The view, its model or its row destroyed while an edit commits, cancels or starts**: no use after free, `editEnded` at most once per edit, and never a commit into another row. Tests in Task 4.
2. **An edit open while the data changes under it** (sort, move, insert above, removal, reset, column hidden or reordered): the editor stays with its cell or cancels, and the user's text is never written to a different cell. Tests in Tasks 4 and 5.
3. **Bad heights from the app**: zero, negative, NaN, infinite or huge values. They count as `rowHeight()`, and a bad row never hides the rows after it. Tests in Task 6.
4. **Heights that keep changing**: delegate content whose height depends on its width, images that load late, and a view resized while scrolled to the bottom. The view settles within one update's layout rounds and does not oscillate, and the first visible row stays put. Tests in Task 7.
5. **A saved table layout from another version of the app**: unknown, missing and duplicated ids, a width below `minWidth` or not finite, and every column hidden. Restoring never throws and leaves a usable table. Tests in Task 2.

---

### Task 1: Main-axis alignment

**Files:**
- Modify: `include/widgetbox/widget.hpp` (beside `enum class Align`, :97), `include/widgetbox/layout.hpp` (:18-60), `include/widgetbox/widgets.hpp` (Panel, :34-55), `src/core/layout.cpp` (`arrangeBoxChildren`, :224), `src/core/layout_detail.hpp` (:73), Panel's `arrange` in `src/core/widgets.cpp`
- Test: `tests/core/test_layout_main_align.cpp` (new)

**Interfaces:**
- Produces: `enum class MainAlign : std::uint8_t { Start, Center, End, SpaceBetween };`, and on Row, Column and Panel a fluent `setMainAlign(MainAlign)` (invalidates layout) with `MainAlign mainAlign() const`. `detail::arrangeBoxChildren` gains a last parameter `MainAlign align = MainAlign::Start`; Dialog's call stays as it is.

- [ ] **Step 1: Write the failing tests** (a Row 300 wide, spacing 10, three children 40 wide unless said otherwise):
  - `"main align places a row's children"`: Start x = 0, 50, 100; Center = 80, 130, 180; End = 160, 210, 260; SpaceBetween = 0, 130, 260. The same numbers as y for a Column and, inside its padding, a Panel.
  - `"main align with one child"`: SpaceBetween gives x 0; Center 130; End 260.
  - `"main align with stretch"`: an unlimited stretch child leaves every mode as Start; a stretch child with `maxSize.w = 60` leaves room that Center then splits.
  - `"main align ignores hidden children"`: hiding the middle child gives SpaceBetween 0 and 260.
  - `"main align overflow starts at the leading edge"`: a Row 100 wide whose children have min width 40 starts at 0 in all modes.
  - `"main align lands on whole units"`: a Row 301 wide, Center: every x is a whole number.
  - `"main align in an unbounded axis is Start"`: a Column with Center inside a ScrollArea.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Free space is the inner main size less the placed sizes, margins and gaps, clamped at 0. Center and End offset the start by the floored share. SpaceBetween adds the free space to the gaps, flooring each running position, so the last child ends at the far edge.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'main align|layout|panel|dialog' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Docs and commit.** layout.md section "Aligning along the row or column". Commit `feat(layout): main-axis alignment for Row, Column and Panel`.

### Task 2: Stable table column ids and saved layouts

**Files:**
- Modify: `include/widgetbox/table_view.hpp` (:67-81, :468-584), `src/core/table_view.cpp` (`setColumns` :437, `addColumn`, `moveColumn`, `setSort`)
- Test: `tests/core/test_table_columns_id.cpp` (new)

**Interfaces:**
- Produces:
  - `std::string TableColumn::id{};` as the last field.
  - `std::optional<std::size_t> TableView::columnIndex(std::string_view id) const;` (an empty id: nullopt).
  - `struct TableColumnState { std::string id; float width = 0; bool visible = true; bool operator==(const TableColumnState&) const = default; };`
  - `struct TableLayoutState { std::vector<TableColumnState> columns; std::string sortColumn; SortOrder sortOrder = SortOrder::Unsorted; bool operator==(const TableLayoutState&) const = default; };`
  - `TableLayoutState TableView::layoutState() const;` and `TableView& TableView::restoreLayoutState(const TableLayoutState&);`
- `setColumns` and `addColumn` throw `std::invalid_argument` for a repeated non-empty id, before changing anything.
- `restoreLayoutState` emits `columnResized`, `columnMoved` and `sortChanged` only for what changed, after all changes are made. The first entry of a repeated id wins. A width that is not finite is ignored; others are clamped to `minWidth`. If the state would hide every column, visibility is not applied. A `sortColumn` that is unknown or not sortable, or an Unsorted order, leaves the table unsorted.

- [ ] **Step 1: Write the failing tests:**
  - `"columnIndex follows a column through moves"`: ids a, b, c; `moveColumn(0, 2)`; `columnIndex("a") == 2`; unknown and empty ids give nullopt.
  - `"a repeated column id throws and changes nothing"` for both functions; two empty ids are fine.
  - `"layoutState round-trips"`: move, resize, hide and sort; restore into a fresh table with the same columns; the two states compare equal.
  - `"restoring a layout from another version"`: unknown id ignored; a new column placed after the known ones in its own order; repeated id; width NaN, -5 and below minWidth; all hidden. No throw, at least one visible column.
  - `"setColumns keeps the sort for a column id that is still there"`: no `sortChanged`; rows still sorted. Without ids the sort is dropped, as test_table_view pins today.
  - `"a handler of a restore may destroy the table"` (ASan-clean).
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** The private `ids_` stay the internal identity; `id` is a lookup on top.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'table|column' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Docs and commit.** `feat(table): stable column ids, saved and restored table layouts`.

### Task 3: Moving rows (gap 11)

**Files:**
- Modify: `include/widgetbox/item_model.hpp` (:38-67), `src/core/item_model.cpp`, `include/widgetbox/item_selection.hpp` and its source, `include/widgetbox/item_view.hpp` (beside `shiftKeys`, :532), `src/core/item_view.cpp` (`shiftKeys` :950, `itemsReordered` :983, `dragKeysShifted`), `src/core/list_view.cpp` (:16-19), `src/core/grid_view.cpp` (:52-73, the marquee's `base` and `before`), `src/core/table_view.cpp` (:72-116)
- Test: `tests/core/test_rows_moved.cpp` (new), additions to `test_item_model.cpp` and `test_item_selection.cpp`

**Interfaces:**
- Produces:
  - `Signal<std::size_t, std::size_t, std::size_t> ListModel::rowsMoved;` placed after `reset`.
  - `void StringListModel::move(std::size_t first, std::size_t count, std::size_t to);` clamps count to the rows that exist and `to` to the rows left; nothing to move, or `to == first`, emits nothing.
  - `void ItemSelection::moveKeys(ItemKey first, std::uint64_t count, ItemKey to);`
  - protected `void ItemView::moveKeys(ItemKey first, std::uint64_t count, ItemKey to);` It remaps the selection, current, anchor, pending, touch, last press, reveal, pooled items' keys and an active drag's keys; the following `itemsReordered` announces.
- `itemsReordered` changes: a pinned item (`pinned()`) takes the index of its key instead of keeping its index, and is parked as a removed row's item when the key is gone. No two items may end on one index.
- A sorted table remaps its permutation and sorts again, as its other handlers do. A `fitRows` column refits (`rowsShifted()`).

- [ ] **Step 1: Write the failing tests:**
  - `"moving rows keeps the selection on the data"`: rows A..H, select B, C and F, current C; move (1, 2, 5) gives A D E F G B C H; selected texts B, C, F; current C; one `selectionChanged`, one `currentChanged`. Repeat upward, and with a block that covers half of a selected range.
  - `"a move that touches no remembered row emits nothing"`.
  - `"StringListModel::move clamps and skips no-ops"`.
  - `"random moves, inserts and removes match a plain model"`: 2,000 steps from a fixed seed; after each, the selected set and the current row equal those of a reference vector of ids. For ListView, a sorted TableView and GridView.
  - `"a focused row field stays with its row"`: a delegate TextField focused with half-typed text; through a list move, a table sort and a `TreeStore::move` the field keeps focus and text and its item's `key()` names the same data.
  - `"a move during a row drag keeps the dragged keys"`; `"a move during a marquee keeps its base selection"`.
  - `"a pending scrollToIndex follows its row"`.
  - `"a selection handler may destroy the view during a move"` (ASan-clean).
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** One shared key mapping: k in [first, first+count) goes to `to + (k - first)`; otherwise remove the block, then open the gap at `to`.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'mov|item|list|table|tree|grid|selection|drag' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Docs and commit.** Release notes as in the constraints. `feat(items): rowsMoved, and focused rows follow their data through a reorder`.

### Task 4: Editing in place, in lists, trees and grids (gap 27)

**Files:**
- Modify: `include/widgetbox/item_model.hpp`, `src/core/item_model.cpp`, `include/widgetbox/item_view.hpp`, `src/core/item_view.cpp` (keys :1298 and :1563, double-click :1256, arrange, afterLayout :655), `src/core/list_view.cpp`, `src/core/tree_view.cpp` (:750-769), `src/core/grid_view.cpp`
- Create: `src/core/item_editor.cpp`
- Test: `tests/core/test_item_edit.cpp` (new)

**Interfaces:**
- Consumes: Task 3's rule that remembered keys follow moves.
- Produces:
  - ListModel: `virtual bool canEdit(std::size_t row, std::size_t column) const;` (false) and `virtual std::optional<std::string> commitEdit(std::size_t row, std::size_t column, std::string text);` (the default refuses with "This item cannot be edited."). TreeModel: the same with `ItemKey item` for the row. StringListModel and TreeStore implement both for column 0.
  - ItemView: `setEditable(bool)` / `editable()`; `setEditOnDoubleClick(bool)` / `editOnDoubleClick()`; `bool beginEdit(ItemKey key, std::size_t column = 0);` `bool commitEditor();` `void cancelEditor();` `bool editing() const;` with fluent forwards on each view.
  - `Signal<ItemKey, std::size_t, TextField&> editStarted;` `Signal<ItemKey, std::size_t, bool> editEnded;`
  - protected virtuals: `bool canEditItem(ItemKey, std::size_t column) const`, `std::optional<std::string> commitItemEdit(ItemKey, std::size_t column, std::string)`, `std::string editText(ItemKey, std::size_t column) const`, `Rect editorBox(std::size_t index, std::size_t column) const`, and `std::optional<std::pair<ItemKey, std::size_t>> nextEditable(ItemKey, std::size_t column, bool backwards) const`. Task 5 overrides them for tables.
- Rules:
  - `beginEdit` returns false when the view is not editable, the key has no row, the cell has a delegate, or the model says no. It scrolls the row into view at once, commits an edit already open first, and does nothing more if that commit is refused.
  - The editor is a pinned child that is not a row: it moves with its row, is clipped by the view, and Tab order treats the view and its editor as one stop.
  - Enter commits. A refusal keeps the editor open with `setInvalidReason(message)` and emits `UiFeedback::Error`; the next change of the text clears it. Unchanged text ends the edit as cancelled without calling the model.
  - Escape cancels and is consumed. Focus loss commits, and a refusal then cancels. A commit caused by focus loss runs after layout, never from inside the removal that caused it. An IME composition's Enter and Escape belong to the composition.
  - After a commit or cancel by key, focus returns to the view and the row is current.
  - Up, Down and the Page keys do not leave the editor or scroll the view.
  - Row removed or model reset: cancel. Row moved: follow. Row changed: keep the user's text.

- [ ] **Step 1: Write the failing tests:**
  - `"F2 edits the current row and Enter commits"`: StringListModel "one","two"; Down, F2, type "zwei", Enter; the model has "zwei", `editEnded(key, 0, true)` once, the view has focus.
  - `"Escape cancels an edit"`; `"unchanged text ends as cancelled"`; `"editing is off by default"` (F2 bubbles, double-click activates).
  - `"double-click edits only when asked"`: with it on, no `activated`; in a tree the row does not toggle.
  - `"a refused commit keeps the editor open"`: a model refusing "" gives the message as the invalid reason, one Error, `editing()` true; clicking elsewhere then cancels and the model is unchanged.
  - `"losing focus commits"`; `"Tab commits and edits the next row, Shift+Tab the previous"`; `"arrow keys stay in the editor"`.
  - `"an open edit follows its row"`: insert above, move, and scroll away and back; the commit lands on the original data.
  - `"an open edit cancels when its row goes"`: remove, reset and `setModel`; `editEnded(..., false)` once and no `commitEdit` call.
  - `"handlers may destroy the view during an edit"`: from `editStarted`, `commitEdit`, `editEnded` and the model's change signal (ASan-clean).
  - `"a commit that opens another edit"`: `beginEdit` from `editEnded` leaves the new edit open.
  - `"a grid edits its caption and a tree its item"`; `"a delegate row is not edited"`; `"composition keys do not end an edit"`.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement** in `item_editor.cpp`. Follow the deferred blur commit in `src/core/property_editors.cpp:74-140`.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'edit|item|list|tree|grid|focus' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Docs and commit.** `feat(items): edit rows in place`.

### Task 5: Editing table cells, and editing through accessibility

**Files:**
- Modify: `include/widgetbox/table_view.hpp`, `src/core/table_view.cpp`, `src/core/item_view.cpp` (accessibility parts :1966-2005), the platform bridges only where they filter actions on cells (`src/native/access_*`)
- Test: `tests/core/test_table_edit.cpp` (new), additions to `test_access_views.cpp`

**Interfaces:**
- Consumes: Task 4's API and protected virtuals; Task 2's `columnIndex`.
- Produces: `TableView::setEditable`, `editable`, `setEditOnDoubleClick`, `editOnDoubleClick`, `beginEdit(ItemKey, std::size_t column)`, `commitEditor`, `cancelEditor`, `editing`, and TableView's own `editStarted` and `editEnded`, whose column is the display index, as its other signals'. The model gets `modelColumn`.
- Rules: F2 edits the first visible editable column of the current row. Double-click edits the cell under the pointer. Tab goes to the next visible editable cell, then to the next row in view order, and closes the editor after the last. A cell's editor covers the cell, scrolls it into view sideways, follows column moves and resizes, and cancels when its column is hidden or removed.
- Accessibility: an editable cell, and an editable row of a list or tree, offers `SetText`, which calls the model through the same path with no editor shown. A refusal returns false.

- [ ] **Step 1: Write the failing tests:**
  - `"F2 and double-click pick the cell"`; `"Tab walks the editable cells"`: three columns with the middle one not editable, two rows: the visited cells in order, then the editor closed.
  - `"a cell edit follows a sort"`: commit a value that re-sorts the table; Tab goes on from the edited row's new place, and the model row written is the original one.
  - `"a cell edit follows its column and cancels when it is hidden"`.
  - `"an edit in a sideways-scrolled table shows its cell"`.
  - `"SetText edits a cell without an editor"`: accepted, refused, not editable.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'edit|table|access' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Docs and commit.** `feat(table): edit cells in place, and SetText for assistive technology`.

### Task 6: Row heights from the app (gap 33, first half)

**Files:**
- Create: `src/core/row_heights.hpp`, `src/core/row_heights.cpp`
- Modify: `include/widgetbox/item_view.hpp` (:185-210 docs, :397-414, :545-552), `src/core/item_view.cpp` (:478-515, Page keys :1528, the items* books), `list_view.hpp`, `table_view.hpp` (TableBody and TableView), `tree_view.hpp`
- Test: `tests/core/test_row_heights.cpp` (new)

**Interfaces:**
- Produces:
  - internal `class detail::RowHeights`: `reset(n, height)`, `insert(first, n, height)`, `remove(first, n)`, `move(first, n, to)`, `set(i, h)`, `height(i)`, `offset(i) -> double`, `total() -> double`, `indexAt(double y) -> std::size_t`. `set`, `offset` and `indexAt` are O(log n); inserts, removes and moves may be O(n).
  - on ListView, TreeView and TableView: `setRowHeights(std::function<float(ItemKey)>)` (empty: uniform again) and `refreshRowHeights()`. ItemView holds the implementation as protected members; GridView does not expose it.
- Rules:
  - The function is asked from afterLayout or handlers, once per row, and again on `rowsChanged` / `itemChanged`, a reset and `refreshRowHeights()`. Inserts ask only for the new rows; removes, moves, sorts and tree expansion ask for no known row again (a tree or a sorted table keeps heights by key).
  - A value that is not finite or not positive counts as `rowHeight()`.
  - Anchor: when heights above the first visible row change, the offset moves by the same amount in the same update, with no `scrollTo` animation. At offset 0 the view stays at 0.
  - Page Down goes to the last row that fits wholly from the current row, and at least one row on.

- [ ] **Step 1: Write the failing tests:**
  - `"row heights index matches a plain sum"`: 5,000 random operations from a fixed seed against a vector of heights.
  - `"rows take the app's heights"`: heights 20, 50, 30 repeating: item bounds, content height, `indexAt` at each border, drop places between and on rows.
  - `"bad row heights count as rowHeight"`: 0, -1, NaN, infinity.
  - `"scrollToIndex and Page keys with row heights"`; `"tree and sorted table keep heights by item"`.
  - `"a height change above keeps the first visible row in place"`, and `"at the top the view stays at the top"`.
  - `"100000 rows of different heights"`: scroll to the end: the last row's bottom is the view's bottom within 0.01, and the function was called 100,000 times, not more.
  - `"uniform rows allocate nothing while scrolling"` (the existing check, repeated on the new code).
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement** the index as a Fenwick tree over doubles; positions narrow to float last, relative to the view, as GridView does.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'height|item|list|table|tree|grid|reveal|visible|scroll' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Docs and commit.** `feat(items): row heights from the app`.

### Task 7: Measured rows (gap 33, second half)

**Files:**
- Modify: as Task 6, plus `src/core/item_view.cpp` `bindRows` (:655-756)
- Test: `tests/core/test_measured_rows.cpp` (new)

**Interfaces:**
- Consumes: Task 6's `detail::RowHeights` and anchor.
- Produces: `enum class RowSizing : std::uint8_t { Uniform, Measured };`, `setRowSizing(RowSizing)` and `rowSizing()` on ListView, TreeView and TableView. `setRowHeights` and Measured exclude each other: the last one set wins.
- Rules:
  - Content is measured at the row's inner width with unbounded height, after bind. A table row takes its tallest delegate cell, each at its column's width. A row with no delegate content keeps `rowHeight()`.
  - A measured height is remembered by key until the row changes, the width changes, or the theme, font or scale does. After a width change remembered heights serve as estimates until measured again. Content that invalidates its own layout is measured again.
  - Corrections settle in the update's layout rounds. If they cannot, the rest waits for the next update, which is requested; there is no loop.
  - `scrollToIndex(i, align)` keeps the target until row i is measured and placed as asked. A user scroll drops it.
  - A view scrolled to the very bottom stays at the bottom when heights change.

- [ ] **Step 1: Write the failing tests** (delegate: a wrapping Label, text length by row):
  - `"measured rows fit their content"`; `"a narrower view measures again"`.
  - `"scrolling up into unmeasured rows does not jump"`: from the middle, scroll up in steps of 30: every row that stays visible moves by exactly 30 each step.
  - `"scrollToIndex lands on an unmeasured row"` for Start, Center, End and Nearest, 10,000 rows; `"a user scroll drops a pending reveal"`.
  - `"content that grows later resizes its row"`; `"a view at the bottom stays at the bottom"`, also on appending with `scrollToIndex(last)`.
  - `"content that never settles does not loop"`: a widget whose height changes on every measure: the update returns and the next frame is requested.
  - `"a table row takes its tallest cell"`; `"rows keep their measured height through a sort, a move and a tree collapse"`.
  - `"an editor in a measured row"`: Task 4's editor stays on its row when the heights above change.
  - `"scrolling measured rows that are already known allocates nothing"`.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the Task 6 pattern plus `measured|edit`, then the full suite. Expect PASS.
- [ ] **Step 5: Docs and commit.** Remove "out of scope" from README.md:228 and the ItemView comment. `feat(items): rows measured from their content`.

### Task 8: Examples onto alignment and column ids

**Files:**
- Modify: `examples/game_ui/core/screens/{loading_screen,main_menu,pause_menu}.cpp`, `examples/inventory/screen.cpp`, `examples/dashboard/main.cpp` (:476, :655, :902), `examples/media_player/player.cpp` (:413), `examples/theme_switcher/main.cpp` (:243), `examples/game_ui/host/tour.cpp` (:341-362), `examples/data_views/main.cpp` (:588-605), `src/core/file_dialog.cpp` (:833-886)

**Interfaces:**
- Consumes: Tasks 1 and 2.

- [ ] **Step 1:** Before changing anything, record the bounds of every widget in each example's screens at its default size with a temporary dump through its smoke path (scratch only, not committed).
- [ ] **Step 2:** Replace each Spacer pair or single push-Spacer by `setMainAlign` only where the bounds stay identical; a removed Spacer also removes a gap. Leave fixed-size Spacers and player.cpp:452,462. List every Spacer kept and why.
- [ ] **Step 3:** Hard-coded column numbers and file_dialog's search by `modelColumn` become ids.
- [ ] **Step 4: Run** the dump again and compare: identical. Then `ctest --test-dir build-gcc -R 'game_ui|inventory|dashboard|media_player|theme_switcher|data_views|file_dialog|file dialog' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Commit** `examples: main-axis alignment and column ids`.

### Task 9: Examples onto editing, moves, saved layouts and measured rows

**Files:**
- Modify: `examples/editor_shell/main.cpp` (:1078-1102 and its hierarchy's store), `examples/data_views/main.cpp`, `docs/superpowers/notes/2026-12-20-v1-gap-audit.md`, `README.md` (the data_views caption, if it no longer fits)

**Interfaces:**
- Consumes: Tasks 2 to 7.

- [ ] **Step 1: editor_shell.** The Rename command calls `beginEdit` on the hierarchy's row; the store's `commitEdit` override applies the naming rule and pushes the one undo entry. The `askText` dialog goes. Smoke checks: rename by F2, a refused name shows its reason, undo restores it.
- [ ] **Step 2: data_views.** The table's text columns are editable; list rows reorder by drag through `StringListModel::move`; a "Save layout" / "Restore layout" pair of buttons uses `layoutState` (kept in memory); a new Feed page has 2,000 rows of wrapped text with `RowSizing::Measured`. Smoke checks for each: one edit, a move that keeps the selection, a round trip of the layout, and a `scrollToIndex` to the middle of the feed that lands.
- [ ] **Step 3: Audit.** Re-run the examples audit for this batch's gaps and record it ("Examples audit, re-run at the end of batch 9b"); mark gaps 11, 27, 33 and the two notes done with their commits; remove the "Batch 9b" carried note.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'editor_shell|data_views' --output-on-failure`, then the full suite and `widgetbox_docs_check`. Expect PASS.
- [ ] **Step 5: Commit** `examples: edit in place, reorder, saved layouts and a measured feed`.
