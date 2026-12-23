# Gap batch 8: lists and layout — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** close gaps 35–39 (grid and table sizing, aspect ratio, scrollbar gutter, aligned and persistent reveal) and the dashboard's font-scale clipping, then delete the examples' workarounds.

**Architecture:** each feature lands in the widget that owns it (ScrollArea, ItemView, GridView, TableView, the box/grid/canvas layouts in `src/core/layout.cpp`, TextEdit), plus one new container, `wb::FlowGrid`. The examples move last, in two tasks.

**Tech Stack:** C++26, doctest, CMake/Ninja, the existing WidgetBox core.

**Spec:** `docs/superpowers/specs/2026-12-23-gaps-b8-lists-layout-design.md`

## Global Constraints

- **Additive.** Existing tests pass unchanged. Every default keeps today's behaviour: GridView min cell width 0, ScrollbarGutter::Overlay, ColumnSizing::Fixed, aspectRatio 0, RevealAlign::Nearest.
- **Appended.** New struct fields (`LayoutParams::aspectRatio`, `TableColumn::sizing/stretch/fitRows`) and new enum values go at the end, so positional and designated initialisers still compile.
- **Scrollbar room.** The gutter is `ScrollArea::kBarThickness + 2 * ScrollArea::kBarInset` (6 + 2·2 = 10 layout units).
- **No new virtual overloads.** The aligned reveal is a new virtual name, `revealRect(Rect, RevealAlign)`, not an overload of `reveal(Rect)`: an override of one overload hides the other, and clang's -Woverloaded-virtual fails CI. Ruling against the spec's word "overload"; same behaviour.
- **Signals and destruction.** UI thread only. A slot may destroy the widget that emitted.
- **No real system access.** No test reaches the session bus, the accessibility bus or the real display.
- **CI traps:**
  - no int-to-float conversion without a cast (clang `-Wimplicit-int-float-conversion`, MSVC C4244);
  - no `std::map::at` with string_view;
  - no range-for over a member of a temporary;
  - `if constexpr` for constant conditions (MSVC C4127);
  - no `[[gnu::...]]` attributes;
  - no ';' in a doctest test name (CMake rejects it);
  - a test subclass that adds fields to a widget whose plain form the same file also creates marks its overrides with a `WB_TEST_NOINLINE` macro (`__attribute__((noinline))` under gcc only), as `tests/core/test_hud.cpp` does.
- **Documentation.**
  - Each public addition gets a doc comment, and the docs gate (`widgetbox_docs_check`) stays clean.
  - New guide `docs/guides/layout.md` (lists, grids, tables, gutters, reveal, FlowGrid, aspect ratio), registered wherever the other guides are listed.
  - The release-notes list in `docs/superpowers/notes/2026-12-20-v1-gap-audit.md` gets every public change that could affect existing code.
  - Internal friends in public headers sit inside `/// @cond WB_INTERNAL` … `/// @endcond`.
- **Commands.**
  - Build: `cmake --build build-gcc -j10`, then check its output for errors before running tests.
  - Tests: `ctest --test-dir build-gcc -R '<pattern>' --output-on-failure`.
  - Test files in `tests/core/` are globbed. New library sources go into the root `CMakeLists.txt` next to `src/core/grid_view.cpp`.
- **Examples.** No helper or workaround for anything this batch adds. Each example's own `--exit` checks move to the new API.

## Review Focus

1. **A reveal before its target exists** (an empty model whose rows arrive later, a TextEdit not yet laid out): the reveal waits and is carried out on the first layout that can. Tests in Task 1.
2. **An Auto gutter at the boundary**: content exactly as tall as the view shows no gutter, and adding one row adds it with no flip back. Tests in Task 3.
3. **Degenerate grid input**:
   - a min cell width wider than the view gives one full-width column;
   - a zero-width view doesn't crash;
   - a height function returning 0, a negative number or NaN gives a height of at least 1.

   Tests in Task 4.
4. **FlowGrid edge cases**:
   - a span larger than the column count is clamped;
   - no children measures as zero;
   - hidden children take no cell.

   Tests in Task 5.
5. **Tables that can't fit**:
   - Stretch columns narrower than their minWidths scroll sideways with no negative widths;
   - FitContent on an empty model is the header's width.

   Tests in Task 6.

---

### Task 1: RevealAlign and reveals that wait for layout (gap 39)

**Files:**
- Modify: `include/widgetbox/widget.hpp` (enum near `Align` :97; `scrollIntoView` :824; `reveal` :1083), `src/core/widget.cpp`
- Modify: `src/core/layout_detail.hpp` (`revealAxis` :28-33)
- Modify: `include/widgetbox/scroll_area.hpp` (`reveal` :234, `scrollToChild` :195), `src/core/scroll_area.cpp` (:427-442, arrange :382-402)
- Modify: `include/widgetbox/item_view.hpp` (`scrollToIndex` :412) and wrappers in `list_view`/`grid_view.hpp` :120/`table_view.hpp` :465 (+ TableBody :250)/`tree_view`, `src/core/item_view.cpp` (:421, arrange :500-518)
- Modify: `include/widgetbox/text_edit.hpp` :924, `src/core/text_edit.cpp` :592-598, `src/core/text_edit_layout.cpp` :1079-1102, :1399-1411
- Test: `tests/core/test_reveal.cpp` (new)

**Interfaces:**
- Produces:
  - `enum class RevealAlign : std::uint8_t { Nearest, Start, Center, End };` in widget.hpp;
  - `void Widget::scrollIntoView(RevealAlign align = RevealAlign::Nearest);`
  - `virtual bool Widget::revealRect(Rect windowRect, RevealAlign align);` — the default calls `reveal(windowRect)`, so old overrides still work for every align;
  - ScrollArea overrides both: `reveal(r)` calls `revealRect(r, Nearest)`;
  - `void ScrollArea::scrollToChild(Widget& child, RevealAlign align = RevealAlign::Nearest);`
  - `void ItemView::scrollToIndex(std::size_t index, RevealAlign align = RevealAlign::Nearest);` plus the same default argument on every wrapper;
  - `void TextEdit::revealPosition(TextPosition p, RevealAlign align = RevealAlign::Nearest);`
  - `float detail::revealAxis(float offset, float view, float viewLen, float pos, float len, RevealAlign align)` (Nearest is today's rule; Start puts pos at view start; End puts pos+len at the view end; Center centres the target, all clamped by the caller as now).

- [ ] **Step 1: Write the failing tests** in `tests/core/test_reveal.cpp`:
  - `"scrollToIndex Center puts the row in the middle of the view"`: a ListView with 100 rows of height h in a 10-row view, `scrollToIndex(50, RevealAlign::Center)`, update; `CHECK(scrollOffset().y == doctest::Approx(50*h - 4.5f*h))`.
  - `"scrollToIndex Start and End align the row's edges"`.
  - `"scrollToIndex Center near the end clamps to the last page"` (index 99).
  - `"a reveal before the first real layout waits for one"`: call `scrollToIndex(50, Center)` before the window has a size (or with a 0×0 view), update once at 0×0, then give it a size and update; the offset is centred.
  - `"a reveal of a row not yet in the model waits for the row"`: empty model, `scrollToIndex(50, Start)`, update, add 100 rows, update; `CHECK(offset == 50*h)`.
  - `"a user scroll, setScrollOffset or a model reset drops a pending reveal"` (three SUBCASEs).
  - `"revealPosition Center centres the line"`: a TextEdit with 200 lines in a 20-line view, `revealPosition({100,0}, RevealAlign::Center)`, update; the first visible line is 100 − 9.5 lines, within one line.
  - `"revealPosition before the first layout is kept until the view has a size"`.
  - `"scrollIntoView Center centres a child in a ScrollArea"` and `"an override of reveal(Rect) still runs for scrollIntoView with an align"` (a subclass that overrides only `reveal(Rect)` and records the call).
- [ ] **Step 2: Run them to see them fail.** `cmake --build build-gcc -j10` fails to compile (no RevealAlign). Expected.
- [ ] **Step 3: Implement.** Pending state carries the align. ItemView keeps `reveal_` (index, key, align) through arranges where the viewport length on the scrolling axis is ≤ 0 or the index ≥ the row count, and drops it on `userScrolled`, `setScrollOffset`, another `scrollToIndex` (replaces it) and a model reset. TextEdit keeps its pending reveal while the view height is ≤ 0. ScrollArea's `scrollToChild` already re-applies inside the next arrange; it keeps the align too.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'reveal|scroll|item_view|list_view|text_edit|grid_view|table' --output-on-failure`. Expect PASS, and the old tests unchanged.
- [ ] **Step 5: Docs.** Doc comments, a release note (new `revealRect` virtual, which may shadow an app member; pending reveals now wait for a real view size instead of being used up by the first layout), a `layout.md` "Revealing" section (create the guide here), and `revealPosition`'s align in `docs/guides/text-edit.md`.
- [ ] **Step 6: Commit** `feat(scroll): RevealAlign, and reveals that wait for a layout that can carry them out`.

### Task 2: Aspect ratio in LayoutParams (gap 37)

**Files:**
- Modify: `include/widgetbox/widget.hpp` (LayoutParams :139-151), `src/core/layout.cpp` (`preferredOf` :53-67, `resolveBox` :152-171, `arrangeBoxChildren` :191-200, `Grid::arrange` :293, `arrangeCanvasChild` :376)
- Test: `tests/core/test_layout_aspect.cpp` (new)

**Interfaces:**
- Produces: `float LayoutParams::aspectRatio = 0.f;` — width over height, appended last; 0 or less, or non-finite, means none.

- [ ] **Step 1: Write the failing tests:**
  - `"a stretched child with aspect 1 in a Column is a centred square"`: Column 300×500 with one stretch child (aspectRatio 1, default crossAlign Fill); its bounds are 300×300 at y = 100.
  - `"aspect 2 in a Row slot narrower than wide fits by width"`: the box is the largest 2:1 box in the slot, centred.
  - `"crossAlign Start puts the fitted box at the cross start"`.
  - `"min size wins over the fitted box"`: minSize {200,200}, slot 150×400 → bounds at least 200×200 (min wins, as clamp does today).
  - `"measure reports the ratio"`: preferred.w 120 with aspect 1.5 measures {120, 80}; with no preferred size and a finite available width, measure gives width × 1/ratio for the height.
  - `"aspect in a Grid cell and on a Canvas child"`: one test each.
  - `"aspect 0, negative or NaN changes nothing"`.
- [ ] **Step 2: Run to see them fail** (no field: compile failure).
- [ ] **Step 3: Implement** one helper in layout.cpp, `Rect fitAspect(Rect slot, const LayoutParams&)`. It takes the largest box with the ratio inside the slot, clamps it to min/max, and places it by crossAlign on the cross axis (Fill counts as Center) and centred on the main axis. Every arrange path calls it after the slot is known. In measure, `preferredOf` derives the missing axis from the known one.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'layout|relayout|grid|canvas|dock' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Docs** (field doc, `layout.md` "Aspect ratio", release note: the new LayoutParams field) **and commit** `feat(layout): LayoutParams::aspectRatio`.

### Task 3: Scrollbar gutter (gap 38)

**Files:**
- Modify: `include/widgetbox/scroll_area.hpp`, `src/core/scroll_area.cpp` (`bar` :444-466, measure :363, arrange :376)
- Modify: `src/core/item_view.cpp` (`contentExtent` :462), `src/core/table_view.cpp` (TableBody `contentExtent` :251, `arrange` :~644 so the header uses the body's narrowed width), `src/core/grid_view.cpp` (`columnsFor` :143 uses the narrowed width)
- Test: `tests/core/test_scrollbar_gutter.cpp` (new)

**Interfaces:**
- Produces:
  - `enum class ScrollbarGutter : std::uint8_t { Overlay, Auto, Stable };` in scroll_area.hpp;
  - `void ScrollArea::setScrollbarGutter(ScrollbarGutter g);` and `ScrollbarGutter ScrollArea::scrollbarGutter() const;`
  - `Size ScrollArea::contentViewportSize() const;` the viewport minus any gutter, which item views and Task 4 lay out against.

- [ ] **Step 1: Write the failing tests:**
  - `"Overlay keeps rows at the full view width"`: today's behaviour.
  - `"Stable keeps room even when nothing overflows"`: a ListView 300 wide with 3 rows; the row width is 290.
  - `"Auto keeps room only while the view scrolls"`: 3 rows give 300; 100 rows give 290.
  - `"Auto at exactly the view height has no gutter, one more row adds it"`: from Review Focus 2.
  - `"a wrapping Label in an Auto ScrollArea is laid out once at the narrower width"`: the label's bounds width is 290, and its height is the wrapped height at 290.
  - `"a GridView's columns and a table's header use the narrower width"`.
  - `"the horizontal axis keeps room at the bottom"`: Stable with horizontal scrolling reduces the height by 10.
  - `"setScrollbarGutter relayouts"`: changing the mode moves rows on the next update.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** The gutter takes 10 off the content's cross size on each scrolling axis that keeps room. Auto lays out at the full size first; if that overflows, it lays out again at the narrower size, and the second pass decides. The bar's track sits in the gutter (the same position it has today).
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'scroll|gutter|item_view|list_view|grid_view|table|tree|overscroll' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Docs** (`layout.md` "Scrollbar gutter"; theming.md and skinning.md mention the gutter next to the bar parts) **and commit** `feat(scroll): ScrollbarGutter, room for the bar on demand or always`.

### Task 4: GridView picks its columns and cell size (gap 35, part 1)

**Files:**
- Modify: `include/widgetbox/grid_view.hpp` (:77-90), `src/core/grid_view.cpp` (`columnsFor` :143, `contentExtent` :150, `itemBox` :158, `visibleRange` :167, `arrange` :192)
- Test: `tests/core/test_grid_view_fit.cpp` (new)

**Interfaces:**
- Consumes: `ScrollArea::contentViewportSize()` (Task 3).
- Produces:
  - `void GridView::setMinCellWidth(float w);` and `float GridView::minCellWidth() const;` (0 means fixed cellSize, the default);
  - `void GridView::setCellHeightForWidth(std::function<float(float)> f);` (an empty function means `cellSize().h`);
  - `Size GridView::cellBox() const;` the cell size in use after the last layout.

- [ ] **Step 1: Write the failing tests:**
  - `"min cell width fills the row exactly"`: view 600, padding 0, spacing 10, min 140. Then `columns() == 4`, `cellBox().w == doctest::Approx(142.5f)`, and the right edge of item 3 == 600.
  - `"height follows the width function"`: `[](float w){ return w + 20; }` gives `cellBox().h == 162.5`.
  - `"a min width wider than the view gives one full-width column"`.
  - `"a zero-width view does not crash and has one column"`.
  - `"a height function returning 0, negative or NaN gives at least 1"`.
  - `"min width 0 keeps the fixed cell size"`.
  - `"the first visible row stays at the top when the column count changes"`.
  - `"setMinCellWidth and setCellHeightForWidth relayout"`.
  - `"padding and a Stable gutter narrow the width the columns fill"`.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Count the columns as floor((w + gap) / (min + gap)), at least 1. Make the cell width (w − gap·(cols−1)) / cols, and compute rows and boxes from that width, so float rounding never loses a column.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'grid_view' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Docs** (`layout.md` "Grids") **and commit** `feat(grid-view): min cell width, cells that fill the row, height for width`.

### Task 5: FlowGrid (gap 35, part 2)

**Files:**
- Create: `include/widgetbox/flow_grid.hpp`, `src/core/flow_grid.cpp`, and add the source to the root `CMakeLists.txt`. Include the header from the umbrella header if there is one, as `grid_view.hpp` is.
- Test: `tests/core/test_flow_grid.cpp` (new)

**Interfaces:**
- Produces `class FlowGrid : public Widget`, with typeName `"FlowGrid"`, a container with no accessibility role of its own (as Row):
  - `FlowGrid& setMinColumnWidth(float w);` (default 160) and `float minColumnWidth() const;`
  - `FlowGrid& setColumnLimits(int minColumns, int maxColumns);` (defaults 1 and 0; 0 means no maximum), plus `int minColumns() const;` and `int maxColumns() const;`
  - `FlowGrid& setStretchColumns(bool on);` (default true) and `bool stretchColumns() const;`
  - `FlowGrid& setContentAlign(Align a);` (default Start; used when not stretching) and `Align contentAlign() const;`
  - `FlowGrid& setSpacing(float s);` (default 8) and `float spacing() const;`
  - `int columns() const;` the count after the last layout.
  - A child's `layout().gridColumnSpan` is honoured, clamped to [1, columns]. A child that doesn't fit the rest of a row starts the next one. Row height is the tallest child in the row, measured at its spanned width. Hidden children take no cell.

- [ ] **Step 1: Write the failing tests:**
  - `"columns follow the min width and widen to fill"`: width 1000, min 240, spacing 16. Then `columns() == 3`, and the children are (1000 − 32) / 3 wide.
  - `"a span-2 child takes two columns and the gap between them"`.
  - `"a span larger than the column count is clamped"`.
  - `"a child that does not fit the row starts the next"`.
  - `"row height is the tallest child at its width"`: a wrapping Label grows the row when it wraps.
  - `"column limits clamp the count"`.
  - `"without stretching the group is centred by contentAlign Center"`.
  - `"no children measures zero, hidden children take no cell"`.
  - `"measure at an infinite width uses one row of min-width columns"`.
  - `"a resize that changes the column count relayouts"`.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement** `measure` and `arrange`, using the layout helpers in `src/core/layout.cpp` (`measuredOf`, `clampSize`) and honouring each child's margin.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'flow_grid|layout' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Docs** (`layout.md` "FlowGrid", release note: `wb::FlowGrid` is a new name) **and commit** `feat(layout): FlowGrid, a responsive grid of widgets`.

### Task 6: Table column sizing (gap 36)

**Files:**
- Modify: `include/widgetbox/table_view.hpp` (TableColumn :46-54, `setStretchLastColumn` :~410), `src/core/table_view.cpp` (`layoutColumns` :596-615, `naturalWidth` :~590, `fitColumn` :490-520), `src/core/table_header.cpp` (resize :318-322, `endResize`)
- Test: `tests/core/test_table_sizing.cpp` (new)

**Interfaces:**
- Produces:
  - `enum class ColumnSizing : std::uint8_t { Fixed, FitContent, Stretch };`
  - TableColumn gains these fields, appended: `ColumnSizing sizing = ColumnSizing::Fixed;`, `float stretch = 1.f;`, `std::size_t fitRows = 0;`
  - `float TableView::displayedColumnWidth(std::size_t column) const;` the laid-out width (add it if no such query exists).

- [ ] **Step 1: Write the failing tests:**
  - `"Stretch columns share the leftover by weight"`: view 600 and one Fixed 300 column, then Stretch columns with weights 1 and 2. They get 100 and 200.
  - `"a Stretch column is never narrower than its minWidth, and the table scrolls sideways instead"`.
  - `"FitContent takes the widest of the header and the first fitRows rows"`.
  - `"FitContent with fitRows 0 measures the rows on screen and only grows while scrolling"`.
  - `"a model reset refits FitContent columns, which may shrink"`.
  - `"a data change, theme change or font scale change refits"`.
  - `"FitContent on an empty model is the header's width"`.
  - `"dragging a column's edge makes it Fixed at the dragged width"`.
  - `"setStretchLastColumn(true) is a Stretch last column"`: the old behaviour holds, and so do the existing tests.
  - `"a double click on the edge fits once and leaves the sizing Fixed"`.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** `layoutColumns` resolves FitContent widths (cached per column, cleared on reset, data change, style change and scale change), then Fixed widths, then shares the rest among Stretch columns by weight, with each Stretch column no narrower than its minWidth. `fitColumn`'s measuring is shared with FitContent. With `fitRows` > 0 it measures the first N model rows, not just the materialised ones.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'table' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Docs** (`layout.md` "Tables", release note: the new TableColumn fields) **and commit** `feat(table): FitContent and Stretch column sizing`.

### Task 7: Examples, part 1: media_player, inventory, code_ide, data_views

**Files:**
- Modify:
  - `examples/media_player/player.cpp`: `minCell` :781-788, `fitGrid` :790-802, `columnNeed` :804-817, `fitTable` :819-831, `fitNowPlaying` :691-695, and the hooks at :72-83 and :626;
  - `examples/media_player/player.hpp` (:61 `kBarRoom`, :210-214), `examples/media_player/library.cpp` (:259-272) and `library.hpp` (:76-82), `examples/media_player/smoke.cpp` (:191-290);
  - `tests/examples/media_player/*`;
  - `examples/inventory/widgets.cpp` (`SlotGrid` :34-62), `examples/inventory/screen.hpp` (:41, :54), `examples/inventory/screen.cpp` (:237, :294, :405, :882) and `examples/inventory/smoke.cpp` (:262);
  - `examples/code_ide/main.cpp` (`afterFirstFrame` :795-827, the table :527-533, run :913-917, check :856-863);
  - `examples/data_views/main.cpp` (:233-238).

**Interfaces:**
- Consumes: everything Tasks 1–6 produce.

- [ ] **Step 1: media_player.**
  - The grid uses `setMinCellWidth` with the widest title's need, as `minCell` measures it today: the minimum width is app data, not a workaround. It also uses `setCellHeightForWidth`.
  - The table uses FitContent for the number and time columns (fitRows = the album's track count) and Stretch for the title.
  - The views use `ScrollbarGutter::Stable` where `kBarRoom` was added.
  - The cover uses `aspectRatio = 1`.
  - Delete `fitGrid`, `gridColumns`, `gridCellWidth`, `columnNeed`, `fitTable`, `fitNowPlaying`, `kBarRoom` and their hooks, and move the smoke and unit checks to the new API.
- [ ] **Step 2: inventory.** `SlotGrid` becomes a FlowGrid (`setStretchColumns(false)`, `setContentAlign(Center)`, the column limits it clamps to today). The sheet and doll column use a gutter instead of the `kBarRoom + 2` paddings. Delete `kBarRoom` and update smoke.cpp:262.
- [ ] **Step 3: code_ide.** Opening the file calls `revealPosition(at, RevealAlign::Center)` directly. Delete the centring in `afterFirstFrame` (and the function if nothing else is left in it). The Problems table uses FitContent for Severity, File and Position and Stretch for Description.
- [ ] **Step 4: data_views.** Its table uses FitContent and Stretch.
- [ ] **Step 5: Run** `cmake --build build-gcc -j10` (check the output), then `ctest --test-dir build-gcc -R 'media_player|inventory|code_ide|data_views' --output-on-failure`. Expect PASS.
- [ ] **Step 6: Commit** `examples: media_player, inventory, code_ide and data_views move onto batch 8`.

### Task 8: Examples, part 2: dashboard at a font scale of 1.5, and the audit

**Files:**
- Modify: `examples/dashboard/charts.hpp` (`CardGrid` :41-67, the chart `measure()`s :117-204), `examples/dashboard/charts.cpp` (:62-122, plot inset :254, sparkline inset :193) and `examples/dashboard/main.cpp` (flags :104-160, cards :477-598, sidebar :417, checks :~807-843)
- Modify: `docs/superpowers/notes/2026-12-20-v1-gap-audit.md` (rows 35–39, examples-audit section, release notes), `docs/guides/layout.md`

**Interfaces:**
- Consumes: FlowGrid (Task 5), ColumnSizing (Task 6).

- [ ] **Step 1: Cards.** `CardGrid` becomes a FlowGrid:
  - choose a min column width that gives today's 4, 2 and 1 columns at 1440, 900 and 720 wide (the `kResizes` check holds);
  - wide cards use `gridColumnSpan`;
  - card heights come from measuring, with the fixed heights deleted (a chart's measure keeps its minimum plot size);
  - delete `CardGrid`.
- [ ] **Step 2: The Recent events table** uses FitContent for Time, Event and Amount and Stretch for Account and Region. Delete the hand widths and the comment.
- [ ] **Step 3: Chart margins.** The left axis margin is the widest axis label plus a gap; the bottom is one label line plus a gap. Both are measured with the chart text style, so they grow with the font factor.
- [ ] **Step 4: Font scale.**
  - Add `--font-scale N`, which sets `ScalePreset::fontScale`; list it in the usage text.
  - The `--exit` check runs once more with the font scale at 1.5.
  - Fail if any visible Label's measured size at its bounds' width is larger than its bounds (text cut off), or if any card's content overflows the card.
- [ ] **Step 5: Run** `ctest --test-dir build-gcc -R 'dashboard' --output-on-failure` and `build-gcc/examples/widgetbox_dashboard --exit --font-scale 1.5`. Expect PASS.
- [ ] **Step 6: Audit.**
  - Mark gaps 35–39 and the font-scale item closed.
  - Re-run the examples audit for this batch's areas: grep the examples for `kBarRoom`, `fitTable`, `fitGrid`, `CardGrid`, `SlotGrid`, `afterFirstFrame`, `setColumnWidth(` and `bounds().h /`, and record each hit or its absence.
  - Complete `layout.md`.
  - Release notes for every public addition.
- [ ] **Step 7: Commit** `examples: dashboard moves onto batch 8 and fits at a font scale of 1.5`, then `docs: gap audit and layout guide for batch 8`.
