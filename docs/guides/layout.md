# Layout: lists, grids, tables and scrolling

This guide covers how WidgetBox's scrolling views place what they show: scroll areas and the
virtualized item views (`ListView`, `TreeView`, `GridView`, `TableView`); how code brings a
widget, a row or a text position into view; how they keep room for their scrollbars; how a
`FlowGrid` flows widgets into responsive columns; how a `WrapRow` puts widgets of different widths
on as many lines as they need; how the layouts keep a widget at an aspect
ratio; how a row or column places children that leave space over; and how a layout keeps
fitting when the text grows. The widgets themselves (models,
selection, keys) are in the README's sections on virtualized views and tables; the text
editor's own scrolling is in the [TextEdit guide](text-edit.md), section 5.

Sizes are layout units, the units of `Widget::bounds()`.

In a right-to-left layout ([languages guide](languages.md#9-right-to-left-layout)) everything here
but the places in a `Canvas` is reflected: where this guide says left it is the right side, and the
other way round, and sideways offsets count from the right. A `Canvas` keeps its children's places
unless you call `setMirrored(true)`.

## Revealing

Four calls scroll something into view. Each takes a `wb::RevealAlign` as its last argument:

| Call | Reveals | Applied |
|------|---------|---------|
| `widget.scrollIntoView(align)` | a widget, in every scrolling ancestor | at once, in each ancestor from the innermost out |
| `scrollArea.scrollToChild(descendant, align)` | a descendant, in this ScrollArea only | at once when laid out, and again in the next arrange |
| `itemView.scrollToIndex(index, align)` | a row (a cell of a GridView) | at the next layout that can |
| `textEdit.revealPosition(position, align)` | a text position's line and x | at the next layout that can |

`ListView`, `GridView`, `TreeView`, `TableView` and `TableBody` forward `scrollToIndex` with the
same arguments and return themselves, so the call chains.

```cpp
list.scrollToIndex(row, wb::RevealAlign::Center);          // the row in the middle of the view
editor.revealPosition({line, 0}, wb::RevealAlign::Center);  // open a file at a line
field.scrollIntoView();                                     // Nearest: the least scroll
```

### Where the target goes

Along each axis that scrolls:

- **`Nearest`** (the default everywhere) scrolls the least: nothing when the target already
  shows, else the nearer edge comes in. A target larger than the view shows its leading edge.
  Keyboard and gamepad focus moves use it.
- **`Start`** puts the target's leading edge (top, or left) at the view's leading edge.
- **`Center`** puts the target's centre at the view's centre.
- **`End`** puts the target's trailing edge (bottom, or right) at the view's trailing edge.

The offset is then clamped to the content, so a target near either end stops short of the place
asked for: `Center` on a list's last row shows the last page, with that row at the bottom.
A reveal jumps, unless the ScrollArea has smooth scrolling on (below). It snaps a live overscroll
(a bounce or stretch) back.

### Reveals that wait for layout

`scrollToIndex` and `revealPosition` record a request that the next layout carries out, so they
can be called right after building a view, in the same frame. A request is kept until a layout
can carry it out:

- the view has a size along the axes it scrolls (a window not shown yet, or a view inside a
  collapsed panel, is laid out at 0 and keeps the request);
- for an item view, the row exists: `scrollToIndex(50)` on an empty list waits until the model has
  51 rows. A reorder (a sort) before then reveals the same data at its new index.

`scrollToChild` reveals at once when the descendant has been laid out, and again inside the next
arrange of the ScrollArea that leaves it a viewport, so a child built in the same frame (a list
in a popup about to open) shows in that first pass.

A waiting request is dropped by:

- a user scroll (the wheel, keys, a pan or a fling, a scrollbar drag, an auto-scroll near an edge
  during a drag), because the user's scroll wins;
- the app's own `setScrollOffset`, because the explicit offset wins (the library's own scrolls,
  such as a log following its tail on `appendText`, keep it);
- another reveal on the same view, which replaces it (a TextEdit's caret move reveals the caret);
- for an item view, a model reset or `setModel`, because each row may hold other data then;
- for `scrollToChild`, the descendant's destruction.

### Smooth scrolling

`ScrollArea::scrollTo(offset, wb::ScrollAnimation{seconds, ease})` animates to an offset. The
default `ScrollAnimation{}` takes 0.25 s with `wb::Ease::OutCubic`. Each frame emits `scrolled`,
and `scrollAnimating()` says whether one runs.

```cpp
area.scrollTo({0, 0}, wb::ScrollAnimation{});                     // back to the top
area.scrollTo({0, 1200}, wb::ScrollAnimation{0.5f, wb::Ease::InOutCubic});
```

`setSmoothScrolling(true)` (off by default) makes the app's reveals animate the same way:
`scrollToChild`, `Widget::scrollIntoView`, `ItemView::scrollToIndex` and
`TextEdit::revealPosition`. The PageUp, PageDown, Home and End keys animate too. A page key
pressed while one runs goes a page past where it was heading, so quick presses add up.

The reveals the toolkit makes by itself stay instant even with smooth scrolling on. Those are a
caret move, an edit or an undo in a text editor, focus following Tab or the arrows, a selection moved by the arrow
keys, a scrollbar track click, keyboard avoidance and the accessibility scroll actions.

One motion owns the offset at a time:

- A new `scrollTo` or animated reveal starts from where the running one has got to and heads for
  the new target.
- `setScrollOffset`, the wheel, a key, a touch, a drag, a fling, a scrollbar drag, an instant
  reveal and `stopFling()` stop it where it is.
- Starting an animation stops a fling and snaps an overscroll.

An animated `scrollToIndex` heads for its row, not for a fixed offset: rows inserted, removed, moved
or sorted meanwhile move the target with the row. When the row itself is removed, or a reset leaves
the model without its key, the animation stops where it is.

The target is clamped against the content again on every frame. If the content shrinks or grows
meanwhile, the animation follows it, and the last frame lands exactly on the target.

The animation runs on the area's animation time, so `Widget::setTimeScale` on it or an ancestor
scales it, and a scale of 0 holds it where it is. Once it ends, nothing ticks and nothing keeps
the app awake. Hiding the area lands it on its target at once, and destroying it ends it.

Flings, overscroll springs and the pull-to-refresh room's spring are not animations: they run
on the app clock (`Context::time()`), so a subtree time scale (or a `ScreenOptions::pauseBelow`
screen above) holds a `scrollTo` or animated reveal but not a fling already moving. Stop the
fling yourself (`stopFling()`) when pausing should stop it too.

With smooth ScrollAreas nested inside each other, a reveal animates each level towards where its
child is when the reveal starts. The outer area aims at the inner area's current rect, not at
the place the inner animation will bring the target to, so only one level lands exactly; the
other can stop short. Turn smooth scrolling on for one of the levels, or reveal instantly, when
the target must land exactly.

The jump is instant when the seconds are not positive and finite, under
`Context::reducedMotion()`, and before the area's first layout (as `setScrollOffset`).

A `ScrollArea` subclass that overrides `tick()` must call `ScrollArea::tick` for the animation
to run. One that places its own reveals in `arrange` passes the offset to
`setArrangeReveal` (animated when smooth scrolling allows) instead of `setArrangeOffset`.

### Pull to refresh

`setPullToRefresh(true)` (off by default) lets a touch pull at the top of a vertical
`ScrollArea` (or a `ListView`, `TableView`, `GridView`) ask for fresh content. Connect
`refreshRequested`, start the reload, and call `endRefresh()` once the new content is in place:

```cpp
list.setPullToRefresh(true);
list.refreshRequested.connect([&] {
    lobby.fetchGames([&](std::vector<Game> games) {   // the app's own reload
        model->setGames(std::move(games));
        list.endRefresh();
    });
});
```

- Pulling down at the top opens a room above the content. The content follows the finger 1:1 up
  to `ScrollArea::kRefreshPull` (64 layout units), then more slowly, on the overscroll's rubber
  band. Content shorter than the view pulls too.
- Letting go with the finger 64 units or more past the top emits `refreshRequested` once and
  holds the room 64 units tall, the content shifted down by it, while `refreshing()` is true. A
  shorter pull closes again and emits nothing. A pull while a refresh runs opens and settles
  back, but does not emit again.
- `endRefresh()` closes the room and clears `refreshing()`. It does nothing when no refresh runs.
  `setPullToRefresh(false)` ends a running refresh without emitting anything.
- Opening and closing spring back as an overscroll does. With overscroll Off, under
  `Context::reducedMotion()` and outside a Context, they are instant and the pull stops at 64
  units.
- Only touch pulls: the wheel, the mouse and the pen never do. A scroll that moves the offset
  into the content (the wheel, keys, a reveal, a pan going on past the room) closes the room at
  once; `refreshing()` stays true until `endRefresh()`.
- The room shows the theme part `refresh` (see the theming guide): a disc with a spinner that
  grows with the pull and turns while refreshing.
- Screen readers get the same request as the accessibility action `Refresh` (see the
  accessibility guide), offered while pull-to-refresh is on and no refresh runs.

### A widget that scrolls its own way

`scrollIntoView` asks each ancestor through the protected virtual
`Widget::revealRect(Rect windowRect, RevealAlign align)`. A widget that scrolls its children
overrides it and returns whether anything moved; it must place its children at once, so that an
outer ancestor sees them where they now are.

Code written before `revealRect` overrides the older `Widget::reveal(Rect windowRect)`, which
keeps working for every `Nearest` reveal (focus moves included). `Widget`'s default `revealRect`
calls `reveal` for every align. `ScrollArea`'s sends `Nearest` through `reveal` and places the
other aligns itself, so a `ScrollArea` subclass (a `ListView`, a `TextEdit`) that overrides only
`reveal` is skipped for `Start`, `Center` and `End`: override `revealRect` too to see those.

## Grids

A `GridView` flows its cells row by row into as many columns as fit. By default every cell is
`cellSize()` (96 x 112), `cellSpacing()` apart (8), and the width left over at the right stays
empty: at 600 wide with no padding, 96-wide cells and a spacing of 10, five columns take 570 and
leave 30.

`setMinCellWidth` makes the cells fill the row instead. The column count is how many cells of at
least that width fit, and the cells widen to share the leftover:

```cpp
grid.setCellSpacing(10).setMinCellWidth(140);
// 600 wide: floor((600 + 10) / (140 + 10)) = 4 columns,
// each (600 - 3 * 10) / 4 = 142.5 wide; the fourth ends at 600.
```

The width is the content viewport's width less the view's padding, so a scrollbar gutter
(below) and the padding both narrow it. A minimum wider than that gives one column as wide as
it, and the count is never below 1. The width comes from the count, not the count from the
width, so float rounding never loses a column, and the app needs no `- 0.01` of its own.
`setMinCellWidth(0)`, the default, keeps the fixed `cellSize().w`.

A minimum that depends on other state, such as the widest caption in the theme's fonts, is a
function instead:

```cpp
grid.setMinCellWidthFor([&] { return widestCaption(grid) + 16; });
```

The library asks it on the same schedule as the height function below: afresh in each measure
and arrange of the view. A theme, font, scale preset or system text scale change lays the grid
out again, so the minimum follows with no code of the app's. Its result is cleaned as
`setMinCellWidth`'s. The two setters replace each other; an empty function goes back to the
number set with `setMinCellWidth`. `minCellWidth()` is the minimum in use: the number, or the
function's result as of the last layout. The function must only compute a width.

`setCellHeightForWidth` sizes the cells' height from their width, for a cover with a caption:

```cpp
grid.setCellHeightForWidth([](float w) { return w + 24; });  // a square cover, a 24 caption
```

Without it the height is `cellSize().h`. It works with the fixed width too. A result that is not
finite, or is under 1, counts as 1. The library asks it afresh in each layout of the view, so a
function that reads other state, such as a caption height measured with the theme's fonts, needs
no resetting: a theme change, a scale preset or a system text scale change lays the grid out
again and the function gives its new height. State of the app's own that changes without a
layout shows at the next one; `invalidateLayout()` asks for it. The function should only compute
a height: it must not change the view or the widget tree.

`cellBox()` is the cell size in use as of the last layout, for code that sizes what it draws in
a cell (a delegate, a thumbnail request at the right resolution). `columns()` is the column
count.

When the column count or the cell height changes (a resize, a new minimum, a new gutter), the
grid row of the first visible cell stays at the top, so the user keeps their place. The current
cell is kept in view when one of the setters changes the geometry.

## FlowGrid

A `GridView` shows model items; a `FlowGrid` is a layout container for widgets that should flow
into as many columns as fit, such as dashboard cards or inventory slots. Its visible children go
left to right in rows:

```cpp
auto& cards = column.add<wb::FlowGrid>();
cards.setMinColumnWidth(240).setSpacing(16);
// 1000 wide: floor((1000 + 16) / (240 + 16)) = 3 columns,
// each (1000 - 2 * 16) / 3 = 322.7 wide.
auto& wide = cards.add<Card>();
wide.layout().gridColumnSpan = 2;  // two columns and the gap between them
```

- `setMinColumnWidth` (default 160) decides the count: as many columns of at least that width
  as fit, never fewer than 1. `setColumnLimits(min, max)` clamps it (defaults 1 and 0, where 0
  means no maximum). `columns()` is the count as of the last layout, and a resize that changes it
  lays the children out again. `setMinColumnWidth(0)` (or any value up to 0) takes the minimum
  from the content: the widest visible child's natural width, margins included (a span-n child's
  divided across its n columns and their gaps), so the count follows the children's text and the
  font scale. A child with `layout().minContent = true` raises the minimum the same way to its
  min-content width (a wrapping `Label`'s widest word or other piece that no line may break, a `Counter`'s natural width), so with a
  fixed minimum too fewer columns fit instead of the child being squeezed; when even one column
  is narrower, the child keeps its width and overflows, as in a `Row`.
- `setColumnStep(step)` (default 1) then rounds the count down to a multiple of the step. 1 column
  is always allowed, and the minimum limit still wins if it is higher. A dashboard whose wide
  cards span 2 uses `setColumnLimits(1, 4).setColumnStep(2)`: as the window narrows the count goes
  4, 2, 1 and never 3, which would leave a lone column beside each wide card.
- `setStretchColumns(true)`, the default, widens the columns to fill the width. With `false` each
  column stays at the minimum width and `setContentAlign` places the group: `Start` (the
  default), `Center` or `End`; a centred or end-aligned group starts on a whole layout unit. An
  inventory bag of fixed slots centres itself that way:

  ```cpp
  bag.setMinColumnWidth(56).setStretchColumns(false).setContentAlign(wb::Align::Center)
     .setColumnLimits(4, 8);
  ```

- `setSpacing` (default 8) is the gap between columns and between rows.
- A child's `layout().gridColumnSpan` is honoured and clamped to the column count, so a wide card
  is full width once only one column fits. A child that does not fit the rest of its row starts
  the next one, leaving the rest of that row empty. `gridColumn` and `gridRow` are ignored.
  Hidden children take no cell.
- A row is as tall as its tallest child, measured at the width it gets (height for width), so a
  card with a wrapping `Label` grows when its column narrows or the text scale grows. In its cell
  a child is placed by its margin and `crossAlign`, as in a `Grid`: `Fill`, the default, fills the
  cell, so the cards of a row are equally tall.
- When stretching, a `FlowGrid` measures as wide as the width it is offered (the columns fill
  it), so in a `Row` beside other widgets it takes all the room; without stretching it measures
  the group's width. Measured at an infinite width (in a horizontally scrolling area), the
  children take one row of minimum-width columns, still within the column limits and step.

## WrapRow

A `WrapRow` puts its children side by side at their own widths, and starts a new line when the next
one doesn't fit. It suits tags, filter chips and rows of buttons. Where all should be equally wide,
use a `FlowGrid`.

```cpp
auto& tags = card.add<wb::WrapRow>();
tags.setSpacing(6).setLineSpacing(4);
for (const std::string& tag : item.tags) tags.add<wb::Button>(tag);
```

- `setSpacing` (default 8) is the gap between children. `setLineSpacing` is the gap between lines; it
  is the same until you set it. `setPadding` keeps room inside the edges.
- `setMainAlign` places the children of each line ("Aligning along the row or column" below), and
  `crossAlign` a child within its line. A line is as tall as its tallest child.
- A child with a `stretch` takes the room left in its own line, such as a search field after some
  chips.
- A child wider than the row gets the row's width, on a line of its own, so a long label there is cut
  or wraps. With a `minSize` or `minContent` wider than the row it stays that wide, and is cut at the
  row's end.
- `lineCount()` is the number of lines after the last layout.
- In a `Row` beside other widgets, give it `layout().stretch = 1` and `layout().preferred.w = 0`.
  Otherwise it asks for its width as if it were alone in the `Row`, and the `Row` may make its
  neighbours too narrow.

## Tables

A `TableView` column's `TableColumn::sizing` says how wide it is:

- `ColumnSizing::Fixed`, the default: its `width`, as before.
- `ColumnSizing::FitContent`: the widest of its title and its cells, plus the header section's
  padding.
- `ColumnSizing::Stretch`: a share of the room the other columns leave, by its `stretch` weight
  (default 1), never narrower than its `minWidth`.

```cpp
table.setColumns({
    {.title = "#", .align = wb::Align::End, .sizing = wb::ColumnSizing::FitContent,
     .fitRows = album.tracks.size()},
    {.title = "Title", .sizing = wb::ColumnSizing::Stretch},
    {.title = "Time", .align = wb::Align::End, .sizing = wb::ColumnSizing::FitContent},
});
```

The columns are laid out in the body's content viewport, so the header and the rows line up
with a scrollbar gutter (below). FitContent and Fixed columns take their widths first, then the
Stretch columns share what is left by weight: at 600 wide, a Fixed 300 column and Stretch
columns of weight 1 and 2 get 100 and 200. A share below a column's `minWidth` holds that column
at its minimum and the rest is shared among the others. When the minimums don't fit, the table
scrolls sideways, as it does for any columns wider than the view. A weight of 0 holds a column
at its minimum. `TableView::displayedColumnWidth(i)` is a column's width as laid out; `width`
stays the stored Fixed width.

`TableColumn::fitRows` picks the rows a FitContent column measures:

- 0, the default: the rows on screen. As the user scrolls, rows that come into view can widen
  the column but never narrow it, so it doesn't jitter.
- N: the model's first N rows, on screen or not, for a width that doesn't depend on scrolling.
  A table of an album's tracks passes the track count. Each of those rows' text is read, so
  keep N to what is needed on a large model.

A column delegate's widgets exist only on the rows on screen, so a delegated FitContent column
measures those whatever `fitRows` says. With `fitRows` 0 it widens as rows come on screen, as
above. With `fitRows` above 0 it measures the rows on screen at each refit only, and does not
widen while the user scrolls.

FitContent widths are measured after the rows are bound, and measured again in full, so a column
can narrow, when the model resets (or `setModel`), when its data changes (`rowsChanged`), when the
theme, the scale preset, the user scale, the fonts or the system text scale change, and when a
hidden column is shown again. A `fitRows` column also refits after rows are inserted or removed.
The app needs no cache of its own and nothing to clear.

The user can still resize: dragging a column's edge makes it Fixed at the dragged width (Escape
puts the width and the sizing back). A double click on the edge, like `fitColumn`, fits the
column to its title and the rows on screen once and leaves it Fixed at that width. Code does the
same: `setColumnWidth` makes the column Fixed at that width, and `setColumnSizing(i, sizing)`
changes one column's sizing, so a "reset column widths" command puts a dragged column back to
FitContent or Stretch without `setColumns`, keeping the column order and the other widths.

`setStretchLastColumn(true)`, the default, is shorthand for a Stretch last column: while no
visible column is Stretch, the last visible one widens to fill the view, never narrower than its
own width. With a Stretch column the last column keeps its own width.

## Scrollbar gutter

A `ScrollArea` draws its scrollbars over the content by default: the bar, 6 thick and inset 2,
covers the right edge of the rows (the left one in a right-to-left layout).
`ScrollArea::setScrollbarGutter` keeps room for it instead, and every item view inherits it
(`ListView`, `TreeView`, `GridView`, and a table's body, which `TableView::setScrollbarGutter`
forwards to):

```cpp
list.setScrollbarGutter(wb::ScrollbarGutter::Auto);
table.setScrollbarGutter(wb::ScrollbarGutter::Stable);
```

- `Overlay`, the default: no room, the bars are drawn over the content.
- `Auto`: room on a scrolling axis only while its content overflows.
- `Stable`: room on every scrolling axis, always, so nothing shifts when the content starts to
  overflow.
- `StableBothEdges`: as `Stable`, and the same room on the opposite edge too (the left for the
  vertical bar, the top for the horizontal one), so centred content keeps even margins, as CSS's
  `scrollbar-gutter: stable both-edges`. The bar sits in the trailing room.

The room is `ScrollArea::kGutterSize` (`kBarThickness + 2 * kBarInset`), 10 layout units: off the
content's width for the vertical bar, and off its height for the horizontal one (twice that under
`StableBothEdges`). The bar's track stays where it is drawn without a gutter, so it sits in the
room. `ScrollArea::contentViewportSize()` is the viewport less that room, as of the last layout,
and `ScrollArea::contentViewport()` the same as a rect: the bounds' origin, moved past the
leading room under `StableBothEdges`. The content is placed from that origin and laid out in
it: list and tree rows, a grid's columns and a table's columns (its header and its rows alike,
so they line up) use its width. The scroll range is the content's size less it, and reveals
place their target inside it, so a row revealed at the bottom isn't hidden under a horizontal
bar. Use it where code used to subtract its own bar width.

A `TextEdit` honours the gutter too: wrapped lines break at the content viewport's width, so text
stays out of the vertical bar's room, and a caret revealed at the bottom stays above the
horizontal bar's room.

`Auto` decides once per layout. The content is measured at the full viewport; if it overflows,
it is measured and laid out again with the room, and that second pass stands, so the gutter can't
flip back and forth. Content exactly as tall as the view has no gutter, and one more row adds it.
A wrapping `Label` in an `Auto` scroll area is therefore measured at both widths but laid out
once, at the narrower one. With both axes scrolling, an axis that fits only once the other bar's
room is taken gets room too. An axis that starts to overflow only in the second pass (content
whose width depends on the height it is given) gets no room in that layout: its bar is drawn
over the content, as under `Overlay`.

A scroll area's measure includes the room it keeps, so a `Stable` area in a `Row` asks for its
content's width plus 10.

## Aspect ratio

`LayoutParams::aspectRatio` keeps a widget at a width-over-height ratio: a cover, a video, a
square thumbnail. 0, the default, means none, and so does a negative or non-finite value.

```cpp
cover.layout().aspectRatio = 1.f;  // a square
cover.layout().stretch = 1;        // as large as the column leaves room for
```

In a `Row`, `WrapRow`, `Column`, `Grid` or `Canvas`, the layout first works out the room it gives the widget
as usual (the slot, after stretch and margins; a Grid cell; a Canvas child's anchored rect). The
widget then gets the largest box with its ratio inside that room and inside its `maxSize`, and
that box is clamped to its `minSize` and `maxSize`. A minimum wins over the ratio, as it wins over
the room everywhere else, so a box held at its minimum may overhang the slot.

The box is placed inside the room:

- across a `Row`, a `WrapRow`'s line or a `Column`, by `crossAlign`; along it, centred;
- in a `Grid` or `FlowGrid` cell or a `Canvas` child's rect, by `crossAlign` on both axes.

`Align::Fill`, the default, counts as `Center`: a stretched square in a tall column sits in the
middle of its slot.

In a `Row` or `Column`, a stretched widget with a ratio takes stretch space only until its box
fills the cross room: in a `Column` 300 wide, a square takes at most 300 of height, and the
spare height goes to the other stretch children, so a cover over a spectrum leaves no empty band
around itself. Only when no other stretch child can take the space (there is none, or each is at
its `maxSize`) does the ratio widget's slot keep it, its box centred as above. Stretch space a
child cannot take is always shared again among the others until none can take more.

Measuring reports a size with the ratio. A preferred width gives the height (`preferred.w = 120`
at a ratio of 1.5 measures 120 x 80), and a preferred height gives the width. With neither, the
widget is measured as usual and its measured width gives the height, so it asks for its natural
size, not for all the room there is: a 100 x 100 thumbnail next to a label in a `Row` stays
100 x 100 and leaves the label its width. Only when that size overflows the space available on
either axis is it shrunk, keeping the ratio, to the largest box that fits. The growing happens
when the layout places it: a stretched widget gets the largest box in its slot, as above. With
both preferred axes set, the preference is used as it is.

## Aligning along the row or column

`setMainAlign` on a `Row`, `Column` or `Panel` says where the children go along the layout's own
direction when they do not fill it: across a `Row`, down a `Column` or `Panel`. It replaces the
empty stretching widgets used as spacers. A `WrapRow` has it for each of its lines.

```cpp
buttons.setSpacing(8).setMainAlign(wb::MainAlign::End);  // OK and Cancel at the right
card.setMainAlign(wb::MainAlign::Center);                // a Panel's content, middle of its height
```

| `MainAlign` | The children |
|-------------|--------------|
| `Start` (the default) | packed at the left or top, the spare space after them |
| `Center` | packed, half the spare space on each side |
| `End` | packed at the right or bottom |
| `SpaceBetween` | the first and last at the two ends, the spare space shared among the gaps; one child stays at the start |

The spare space is what is left of the padded inside after the children's sizes, their margins and
the spacing. Hidden children take none. Sizes do not change, only positions. `crossAlign` still
places each child across.

The edges are exact, and what floats between them is rounded down to a whole layout unit:

- `Center` rounds down where the group starts (never before the leading edge); the children
  follow at the exact spacing, so a fractional size leaves the next one fractional.
- `End` puts the end of the last child exactly at the far edge, the others before it at the exact
  spacing. With fractional sizes the positions are fractional.
- `SpaceBetween` keeps the first child at the leading edge and ends the last one exactly at the
  far edge, as a stretching `Spacer` between them does. It rounds down the positions of the
  children between them (never into the child before).

`Start`, and any layout with no spare space, keeps its positions as they are, fractions included.
Spare space below 0.01 units, which is rounding error, counts as none.

There is nothing to align, and every value looks like `Start`, when:

- a stretch child takes the spare space. One stopped by its `maxSize` leaves the rest to align;
- the children overflow: they start at the left or top, whatever the value;
- the layout is only as large as its content, as a `Column` in a `ScrollArea` is along the
  scrolling axis (the area gives it its natural height).

A widget with an aspect ratio that keeps stretch space keeps it inside its own slot, its box
centred there, as above.

## Text that grows

A user's larger text (`ScalePreset::fontScale`, the system text size) makes every label ask for
more room. A layout built from measured sizes follows it with no code of the app's; one built
from fixed sizes cuts text off. The dashboard example fits at a font scale of 1.5
(`widgetbox_dashboard --font-scale 1.5`) with these pieces:

- **Cards in a `FlowGrid`, with no fixed heights.** A row of cards is as tall as its tallest card
  measured at its width, so cards grow with their text. Its cards stay 4, 2 or 1 to a row as the
  window narrows: `setMinColumnWidth(250).setColumnLimits(1, 4).setColumnStep(2)`.
- **Text that keeps its content size (`minContent`).** A `Row` or `Column` too small for its
  children shrinks them all in proportion, and labels are cut off. A child with
  `layout().minContent = true` never shrinks below its min-content size on the layout's main
  axis: what it measures with no room on that axis. For a wrapping `Label`, `Checkbox`, `Radio` or
  `Switch` that is its widest word (with the box beside it), so it wraps to more lines instead and
  the `Row` grows taller (height for width); other widgets (a `Counter`, a non-wrapping `Label`)
  keep their natural size. The others take the
  shrink. `maxSize` still caps it, a larger `minSize` wins, and when every child is at its floor
  the rest overflows and is clipped. In a `WrapRow` only a child alone on its line is narrowed, and
  not below this. In a `FlowGrid` it raises the minimum column width, so the
  cards drop to fewer columns before a counter is cut. In a `Grid` it keeps a stretch column (or
  row) at least as wide as its minContent cells need, and a Grid measures each cell's height at
  the width its columns give it, so a wrapping `Label` in a narrow column gets the lines it
  needs:

  ```cpp
  auto& row = card.add<wb::Row>();
  auto& delta = row.add<wb::Counter>();
  delta.layout().minContent = true;            // keeps its width
  auto& note = row.add<wb::Label>("vs previous period");
  note.setWrap(true);
  note.layout().minContent = true;             // down to "previous", then a second line
  ```

  Add `stretch = 1` only where the widget should also take spare room (a title that pushes a
  legend to the right edge).
- **A scroll area that takes what is left.** A `ScrollArea` with `stretch = 1` under a header in
  a `Column` also gets `preferred.h = 0`: otherwise it asks for its whole content's height, and
  the `Column` shrinks the header to make room for it.
- **Lists that show N rows (`setVisibleRows`).** An item view scrolls, so its own measure is all
  its rows. `ItemView::setVisibleRows(6)` makes its natural height six rows at the current row
  height instead (fractions allowed), plus a horizontal scrollbar gutter's room when one is kept.
  It is measured with the current fonts, so it grows with the font scale: write rows, not layout
  units. A GridView counts rows of cells with the spacing between them and its padding;
  `TableView::setVisibleRows` adds the header. A layout can still give the view more room
  (`stretch`) or less.
- **A header that moves its controls below its titles.** A two-column `FlowGrid`
  (`setColumnLimits(1, 2)`) holding the titles and a `Row` of controls puts the controls on a
  line of their own when both don't fit side by side. `setMinColumnWidth(0)` makes its columns
  as wide as the wider child's natural width, so the switch follows the controls' and titles'
  text at any font scale, with no width written down.
- **Table columns from their content.** `FitContent` columns refit when the font changes, and
  `Stretch` columns share the rest, so no column width is written down.
- **Margins measured from text.** A custom widget that draws text (a chart's axis labels) sizes
  its margins with `Widget::measureText` in its own text style, in `measure()` and when it is laid
  out, so they grow with the font scale too.

The dashboard's `--exit` check measures every visible `Label` and `Counter` at the width it was
given and fails if one needs more room than it has, or if a card's content overflows the card; its
smoke tests run it at 1 and at 1.5.

### When the text has too little room

**Let it wrap first.** `setWrap(true)` on a `Label`, `Checkbox`, `Radio` or `Switch` breaks the text into
lines, and the widget grows with them. Of a `Checkbox` the box stays beside the first line, and a click on
any line toggles it. Small text is hard to read, above all for the people who made their text larger.

**Shrinking suits a short text in a fixed place:** a button among others of its size, or the title of a
card in a game.

```cpp
title.setShrinkToFit(14);      // a Label: from its own size down to 14
playButton.setShrinkToFit(12);
```

- The number is the least font size, in layout units. It grows with the user's text size. 0, the default,
  turns it off.
- The widget still asks for the room of its full size. The text shrinks only when it gets less, or when
  a wrapped text has more lines than `setMaxLines` allows or a word wider than the room. It goes down in
  half-unit steps, to the largest size that fits. With more room it grows back.
- One line fits when it is no wider than the room. Wrapped text in a `Label` fits when all its lines do,
  within `setMaxLines` too, and no word is cut in two.
- What doesn't fit at the least size is cut, elided or wrapped as you have set.
- Rich text shrinks as a whole, its prompts and images too. Letter spacing, outline and shadow keep their
  sizes.
- Each widget finds its own size, so two labels side by side can differ. A smaller text keeps its middle,
  so it stands a little higher than larger text beside it.
- Each new size has to be worked out and drawn. Where the room changes in every frame, as in an animation,
  let wrapped text keep a least size not far below its own.
