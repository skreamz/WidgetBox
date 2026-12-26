# Gap batch 9b, item views and layout leftovers: design

Date: 2026-12-25. Status: for the user's approval. Part of the v1.0 gap programme
(docs/superpowers/notes/2026-12-20-v1-gap-audit.md): gaps 11, 27 and 33, and the smaller notes on
Row and Column main-axis alignment and a stable `TableColumn` id. The user approved adding this
batch on 2026-12-23.

## Intent

Lists, tables and trees should handle what real apps do with them: reorder rows without losing
the selection, rename an item in place, show rows of different heights (a chat log, a feed), and
remember a table's column layout between runs. Rows and columns of widgets should centre or spread
their children without invisible spacers.

Today's workarounds: editor_shell renames through a dialog, media_player switches one fixed row
height by hand, the file dialog searches for its columns by model index on every resize, and the
examples centre and spread content with pairs of Spacers.

## Approaches

- **Extend the shared ItemView (chosen).** Moves, editing and row heights go into the base that
  list, table and tree already share, so they work the same in all three. Uniform rows keep
  today's arithmetic and cost.
- **Separate widgets** (an EditableList, a VariableList). Simpler inside, but an app could not
  combine them, and tables and trees would be left out.
- **Leave rows to delegates.** An app can already put a TextField in a row, but it must then write
  the focus, commit, cancel and recycling rules itself, and delegates cannot change row heights.

## Goals and decisions

### 1. Moving rows (gap 11)

- `Signal<size_t, size_t, size_t> ListModel::rowsMoved`: first, count, to. `to` is counted after
  the rows left their old place, as `TreeModel::childMoved` does. Emitted once, after the move.
- `StringListModel::move(first, count, to)`, clamped; a move that changes nothing emits nothing.
- ListView, TableView (sorted or not) and GridView keep the selection, current row, anchor,
  pressed row, pending reveal, marquee and running drag on the same data.
- `selectionChanged` and `currentChanged` are emitted when the selected or current keys changed.
  In a list the key is the row index, so a moved selected row does change them.
- A row that holds focus stays with its data through a move. Today a table sort or tree move can
  leave a focused row widget over another row's data. This fixes that too.
- A model that never emits `rowsMoved` works as before. App code that mirrors a ListModel by its
  signals must handle the new one; the release notes say so.

### 2. Editing in place (gap 27)

- **The model decides and writes.** New virtuals, on ListModel by row and column and on TreeModel
  by item and column:
  - `bool canEdit(...) const`, default false;
  - `std::optional<std::string> commitEdit(..., std::string text)`: nullopt accepts, a message
    refuses. This is the property grid's convention. The model emits its usual change signal.
  - StringListModel and TreeStore implement both for column 0.
- **The view opts in** with `setEditable(bool)`, default false, so no existing app changes.
- **Starting:** F2 on the current row; `beginEdit(key, column = 0)` from code; and a double-click
  if `setEditOnDoubleClick(true)`, which then replaces that double-click's activation. Typing keeps
  its type-ahead meaning. An app Command on F2 still wins, as Commands do today.
- **The editor** is one TextField per view, placed over the cell's text with everything selected.
  `Signal<ItemKey, size_t, TextField&> editStarted` lets the app add a validator, a filter or a
  length limit.
- **Ending:** Enter commits and Escape cancels. Losing focus commits; if the model refuses then,
  the edit is dropped. A refusal on Enter keeps the editor open, marks it invalid and shows the
  message. `Signal<ItemKey, size_t, bool> editEnded` says whether it was committed.
- **Tab and Shift+Tab** commit and go to the next or previous editable cell of a table, on to the
  next row at the end. In a list or tree they go to the next or previous editable row. Up and Down
  do not leave the editor.
- **While an edit is open:** scrolling keeps it on its row; a sort or a move takes it along; a
  change to the row's text keeps what the user typed; removing the row or a model reset cancels.
- Works in ListView, TreeView, TableView and GridView (the tile's caption). A cell with its own
  delegate widget is not editable this way.
- Accessibility: an editable cell or row offers SetText, which goes through `commitEdit`.

### 3. Rows of different heights (gap 33)

- ListView, TableView and TreeView gain two opt-in modes. Uniform rows stay the default and keep
  their current path.
  - **`setRowHeights(std::function<float(ItemKey)>)`:** the app knows each height. The view asks
    once per row and remembers it. `rowsChanged` asks again for those rows, and
    `refreshRowHeights()` for all.
  - **`setRowSizing(RowSizing::Measured)`:** each row's delegate content is measured at the view's
    width as it comes on screen. Rows not yet seen count as `rowHeight()`. A row without a delegate
    keeps `rowHeight()`.
- **No jumping.** When a height above the view changes, or an estimate is corrected, the first
  visible row stays where it is. This applies only in these two modes.
- `scrollToIndex` in Measured mode lands on the right row even when the rows between were never
  measured: it corrects itself as the target comes on screen.
- Page Up and Page Down move by the rows that fit in the view. `rowHeight()` stays the uniform
  height, or the estimate. `setVisibleRows(n)` still means n times `rowHeight()`.
- Offsets are kept in double, and finding the row at a position is logarithmic, so 100,000 rows
  stay fast. No app code runs during layout, as today.
- GridView keeps equal tiles.

### 4. Main-axis alignment

- `enum class MainAlign { Start, Center, End, SpaceBetween }` and `setMainAlign` on Row, Column and
  Panel. Start is the default and is today's behaviour.
- It places the space left after stretch children took theirs. With a stretch child that has no
  maximum there is none, so nothing changes.
- SpaceBetween keeps at least the spacing; with one child it acts as Start. Content that does not
  fit starts at the leading edge, so its beginning is never cut off. Center's
  group and the children between SpaceBetween's first and last fall on whole layout units, as
  FlowGrid's do; the last child of End and SpaceBetween ends exactly at the trailing edge.
- A Dialog's button row and other built-in layouts do not change.

### 5. Stable table columns

- `std::string TableColumn::id`, the last field, empty by default. `addColumn` and `setColumns`
  throw `std::invalid_argument` for a duplicate id that is not empty.
- `std::optional<size_t> TableView::columnIndex(std::string_view id) const`. The signals and index
  functions keep their signatures.
- `TableLayoutState TableView::layoutState() const` and `restoreLayoutState(const
  TableLayoutState&)`: a plain struct with each column's id, width and visibility in display order,
  and the sort column and order. The app stores it as it likes. Restoring ignores ids the table no
  longer has, and puts columns the state does not know after the known ones. Columns without an id
  are left out.
- `setColumns` keeps the sort when the sorted column's id is still there.

## Examples moved onto this

- editor_shell renames in its hierarchy in place instead of through a dialog.
- data_views edits table cells, reorders list rows by drag with `move`, saves and restores its
  column layout, and gains a feed page with measured rows.
- game_ui, inventory, dashboard, media_player and theme_switcher replace Spacer pairs with
  `setMainAlign` where the result is identical.
- The file dialog and the examples' hard-coded column numbers use ids.

## Non-goals

- Built-in editors other than text (check boxes, choices, dates): use a column delegate.
- A current cell in tables, and starting an edit by typing.
- Wrapping the text of rows without a delegate; sticky group headers.
- Inserting or removing single table columns.
- Right-to-left layout, which is batch 11 (gap 34). `MainAlign::Start` is named so that it can
  follow it.

## Compatibility

Additive and opt-in, apart from these, which go in the release notes:
- a focused row widget now follows its data through a table sort or a tree move;
- `setColumns` can keep the sort, but only for columns that were given an id;
- a subclass of ListModel or TreeModel with its own `canEdit` or `commitEdit` now overrides or
  hides the new virtuals.

## Testing

Tests in tests/core for each goal, written first, including:
- moves up, down, as a block and across a selection edge, in all three views, sorted tables, and
  during a drag;
- a random sequence of inserts, removes and moves checked against a simple model, for selection
  and for row heights;
- every way an edit can start and end; a refusal; a handler that destroys the view during a commit;
  and an open edit through scroll, sort, move, removal and reset;
- both height modes for hit testing, reveals, Page keys, drop places and the anchor, with 100,000
  rows, and a zero-allocation check while scrolling uniform rows;
- each alignment with stretch, maximum sizes, hidden children and overflow;
- column ids: duplicates, restore with missing and new columns, and the sort.

## Risk

Measured rows are the hard part: heights are only known after a row is built, so estimates are
corrected while the user scrolls. They are built last among the library tasks, on top of the
app-supplied heights, so the rest does not depend on them.

## Left to the builder

Internal structure, the height index, the editor's theme part name, and `TableLayoutState`'s field
names.
