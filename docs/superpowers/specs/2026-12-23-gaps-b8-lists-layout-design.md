# Gap batch 8: lists and layout (design)

**Status:** for approval. **Gaps:** 35 to 39 of the v1.0 gap audit
(`docs/superpowers/notes/2026-12-20-v1-gap-audit.md`), plus the dashboard's text cut off at a
font scale of 1.5.

## Why

Grids, tables and scroll views are where apps fight the layout most. Today the examples carry
their own code for things a 1.0 toolkit should do:
- media_player fits its album grid's cells and its track table's columns by hand (about 60 lines);
- dashboard builds its own card grid widget (about 90 lines), with fixed card heights and
  hand-sized table columns, so its text is cut off when the font scale is 1.5;
- inventory builds its own slot grid and, like media_player, copies the scrollbar's size to keep
  content out from under it;
- code_ide waits a frame and does the scroll arithmetic itself to centre a line.

The user's rule holds: when this batch ends, the examples carry no helper for anything listed here.

## Goals and decisions

### 1. GridView picks its columns and cell size (gap 35)

- `GridView::setMinCellWidth(float)`: when above 0, the column count is how many cells of at least
  that width fit, and the cells widen to fill the row exactly (no leftover, no 0.01 tricks).
  0 (the default) keeps today's fixed `cellSize()`.
- `GridView::setCellHeightForWidth(std::function<float(float width)>)`: the cell height for a
  given cell width (a cover plus a caption: `width + captionHeight`). Without it the height is
  `cellSize().h`.
- `GridView::cellBox()` returns the cell size in use, for apps that size cell content.
- The first visible row stays at the top when the column count changes, as now.

### 2. FlowGrid, a responsive grid of widgets (gap 35, dashboard and inventory)

dashboard's cards and inventory's slots are widgets, not model items, so they need a layout
container rather than a GridView:
- `wb::FlowGrid` lays its children out left to right in rows.
- `setMinColumnWidth(float)` sets how many columns fit; `setColumnLimits(min, max)` clamps the
  count.
- `setStretchColumns(bool)`: true (the default) widens columns to fill the row; false keeps them
  at the minimum width and places the group by `setContentAlign(Align)`, which is how inventory
  centres its bag.
- A child's `layout().gridColumnSpan` is honoured, clamped to the column count, so dashboard's
  wide cards still span.
- Row height is the tallest child measured at its column width (height for width). Cards grow with
  their text, which is what fixes the font-scale clipping.
- Spacing comes from `setSpacing(float)`, like Row and Column.

### 3. Table column sizing (gap 36)

- `TableColumn::sizing`, a `ColumnSizing`:
  - Fixed (the default): `width`, as now;
  - FitContent: the widest of the header and the rows;
  - Stretch: a share of the space left over, by `TableColumn::stretch` (a weight, default 1),
    never narrower than `minWidth`.
- `TableColumn::fitRows`: 0 measures the rows on screen; N measures the first N rows, for a stable
  width that doesn't depend on scrolling.
- FitContent widths are worked out again when the model resets or its data changes, and when the
  theme, scale or font changes. While scrolling with `fitRows` 0, a column only grows until the
  next reset, so it doesn't jitter.
- Dragging a column's edge makes it Fixed at the dragged width. A double click on the edge still
  fits it once.
- `setStretchLastColumn(true)` stays as shorthand for a Stretch last column.
- Widths that don't fit the view still scroll sideways, as now.

### 4. Aspect ratio (gap 37)

- `LayoutParams::aspectRatio` (width over height; 0, the default, means none).
- Measure reports a size with that ratio.
- In Row, Column, Grid and Canvas, the widget gets the largest box with that ratio inside the
  space the layout gives it, within its min and max size, placed by its cross alignment (centred
  for Fill).
- media_player's Now Playing cover becomes `aspectRatio = 1`.

### 5. Scrollbar gutter (gap 38)

- `ScrollArea::setScrollbarGutter(ScrollbarGutter)`, which item views inherit (ListView, TreeView,
  TableView's body, GridView):
  - Overlay (the default): bars drawn over the content, as now;
  - Auto: room for the bar is kept on an axis only while it scrolls;
  - Stable: room is always kept on the scrolling axes, so content never shifts when it starts to
    overflow.
- The room is the bar's thickness plus its insets, so apps stop copying `kBarRoom`.
- With a gutter, item rows, a GridView's columns and a table's header all use the narrower width.
- Auto decides once per layout: if the content overflows at the full width, it is laid out again
  at the narrower width. That second pass decides, so it can't flip back and forth.

### 6. Revealing at a position (gap 39)

- `enum class RevealAlign { Nearest, Start, Center, End }`. Nearest, the default, is today's
  least-scroll behaviour.
- An optional align argument on:
  - `TextEdit::revealPosition`;
  - `ItemView::scrollToIndex` and its ListView, GridView, TableView and TreeView wrappers;
  - `ScrollArea::scrollToChild`;
  - `Widget::scrollIntoView`.
- `reveal(Rect)` gains an overload with an align; the old one calls it with Nearest, so widgets
  that override it keep working.
- A pending reveal is kept until a layout can carry it out: the view has a real size and, for an
  item view, the row exists. It is dropped by a user scroll, another reveal, `setScrollOffset`, or
  a model reset.
- code_ide's after-first-frame centring becomes `revealPosition(at, RevealAlign::Center)` when the
  file opens.

### 7. The dashboard at a font scale of 1.5

- FlowGrid's height for width (section 2) and FitContent and Stretch table columns (section 3)
  remove the fixed card heights and column widths.
- The dashboard's charts size their axis margins from their measured label text instead of fixed
  44 and 36 units. That is example code, not a workaround.
- dashboard gains a `--font-scale N` flag, and its `--exit` check runs once more at 1.5 and fails
  if any label is cut off.

### 8. Examples

- media_player: `minCell`, `fitGrid`, `gridColumns`, `gridCellWidth`, `columnNeed`, `fitTable`,
  `fitNowPlaying` and `kBarRoom` go.
- dashboard: `CardGrid` goes, as do the fixed card heights and the hand-sized columns.
- inventory: `SlotGrid` becomes a FlowGrid, and `kBarRoom` and its paddings go.
- code_ide: `afterFirstFrame`'s centring goes, and its Problems table uses FitContent and Stretch.
- data_views: its table uses FitContent and Stretch.
- Each example's checks move to the new API. The gap audit, release notes and guides are updated:
  the layout, item views, theming and text-edit guides.

## Non-goals

- Masonry layouts with columns of uneven heights, and FlexBox-style wrapping with grow and shrink.
  FlowGrid rows have even columns.
- Columns sized as a percentage, and user-resizable Stretch columns that keep their proportions.
- Auto-hiding or fading scrollbars.
- Smooth animated reveal (reveal jumps, as now).

## Compatibility

All additions; defaults keep today's behaviour. The release notes cover:
- new public names, which may shadow members of app subclasses;
- `reveal`'s new overload;
- pending reveals now waiting for a real view size instead of being used up by the first layout.

## Left to the builder

Internal structure, how FitContent caches row measurements, test layout, and the exact layout
passes for the Auto gutter, within the rules above.

## Addendum (gaps 50 and 51, found by the dashboard's font-scale check)

**Status:** for approval.

### Why

The dashboard's new fit check at a font scale of 1.5 found two more things an app can't do:
- **Text that won't shrink.** When a Row or Column is too small, every child shrinks in
  proportion, text widgets included, so their text is cut. CSS avoids this by default
  (`min-width: auto`).
- **A list that shows N rows.** An item view has no natural height for "show 6 rows". Apps fix a
  height in layout units, so at a larger font scale fewer rows fit.

### Decisions

1. **Keeping content size (gap 50).**
   - `LayoutParams::minContent` (bool, appended, default false). When true, the child never
     shrinks below its min-content size on the layout's main axis.
   - The min-content size is what the child measures at zero room on that axis. For a wrapping
     Label that is its widest word; for other widgets it is their natural size.
   - When every child is at its floor, the overflow is clipped, as today.
   - It applies in Row, Column, Grid and FlowGrid.
   - Default off, so no existing layout moves. The layout guide recommends it for text in tight
     rows.
2. **FlowGrid columns from content (gap 50).** `setMinColumnWidth(0)` means "the widest child's
   natural width", so the dashboard's header needn't guess 340.
3. **Visible rows (gap 51).**
   - `ItemView::setVisibleRows(float rows)`, where 0 (the default) means today's behaviour. The
     view's natural height is then that many rows, plus its padding, the gutter's room and, for
     TableView, its header.
   - For GridView, it counts rows of cells, with the spacing.
   - It is measured with the current fonts, so it grows with the font scale.
   - A layout can still give the view more or less room.
4. **Dashboard.** Its labels use `minContent`, its header uses the content-sized FlowGrid, and its
   events table uses `setVisibleRows(6)`. The check at 1.5 stays.

### Non-goals

A CSS-style flex-shrink weight per child; a default-on content minimum.
