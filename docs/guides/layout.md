# Layout: lists, grids, tables and scrolling

This guide covers how WidgetBox's scrolling views place what they show: scroll areas and the
virtualized item views (`ListView`, `TreeView`, `GridView`, `TableView`), and how code brings a
widget, a row or a text position into view. The widgets themselves (models, selection, keys) are
in the README's sections on virtualized views and tables; the text editor's own scrolling is in
the [TextEdit guide](text-edit.md), section 5.

Sizes are layout units, the units of `Widget::bounds()`.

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
A reveal jumps; it does not animate. It snaps a live overscroll (a bounce or stretch) back.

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
