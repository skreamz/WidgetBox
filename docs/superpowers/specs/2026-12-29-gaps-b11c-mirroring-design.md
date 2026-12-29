# Gap batch 11c, mirrored layout: design

Date: 2026-12-29. Status: waiting for approval. Second half of gap 34, after batches 11 (languages)
and 11b (right-to-left text). Batch 12 (game hosting) follows.

## Intent

In an Arabic or Hebrew app the whole window reads from the right: the sidebar on the right, the
checkbox right of its text, the scrollbar on the left, a submenu opening to the left. Today the text
reads correctly, but every widget still stands as in English.

One call should do it: `ctx.setLayoutDirection(wb::LayoutDirection::RightToLeft)`.

## Approaches

- **Each container and widget mirrors its own parts, through one shared helper (chosen).** A widget
  works out its places as today, then reflects them inside its own box. What is drawn and what is
  clicked use the same rectangle, so they cannot disagree. About 35 widgets need work.
- **Reflect everything at one central point.** Less code, but most widgets draw parts that are not
  child widgets (tabs, table headers, tree arrows). Those would stay put while the children moved.
- **Draw the window through a mirror and turn text and pictures back.** Every app-drawn widget and
  every shader would come out backwards.
- **Leave it to apps** (reverse the rows yourself). Does nothing for the inside of a widget.

## Decisions

### 1. The setting

- `Context::setLayoutDirection`, and `Widget::setLayoutDirection` for a subtree (unset: inherited).
  `Widget::layoutDirection()` tells the direction in force. The default is `LeftToRight`.
- It is inherited as a theme is: a menu, popup or tooltip follows the widget it belongs to. It can
  change while the app runs, with menus and dialogs open.
- **Setting a language does not set it.** The app decides, as with strings. New
  `wb::languageDirection("ar-EG")` gives the direction for a language code.

### 2. What Start, End, Left and Right mean

This has to be settled before 1.0.

- **`Start` and `End` follow the direction** everywhere: alignment, popups, toasts, reveals.
- **Margins, padding and offsets are mirrored with the layout:** `left` is then the side where reading
  starts. *This changes what batch 11's outlook said ("Left and Right stay physical").* A row indented
  by 24 on the left would otherwise keep its indent on the wrong side, in every app and theme.
- **Named sides stay where they say:** `Placement::Left`, `Edge::Left`, `NavDirection::Left`, swipes.
  `Placement` gains `Start` and `End`, and `SlideFrom` gains `Start` and `End`.
- **Defaults follow the direction:** submenus, toasts, a pushed screen (`SlideFrom::End` becomes the
  default, the same as `Right` today), and a `ValueBar` whose fill side was never set.
- The safe area, window edges and pointer positions are the screen's own and are never mirrored.

### 3. Text

- `Start` in a label, field or `TextSpec` is the side where the **layout** starts, not the text. A
  Hebrew name in an English list stays in line with the others, and an English one in an Arabic list.
- Text without any letters ("-5", "12/30") still reads left to right, or the minus would move.
- New `TextField::setTextAlign`, as `Label` has. It uses the same shift that mirroring needs.
- **`TextEdit` mirrors too:** rows start at the right, with the gutter and scrollbar on the other
  side. An Arabic comment box that starts at the left would look unfinished.

### 4. What mirrors

- **Containers:** Row, Grid, FlowGrid, Column's cross direction, Splitter, ScrollArea, screens.
- **Controls:** buttons, checkboxes, switches, sliders, progress bars, number, date and combo fields,
  calendar, menus, toolbars, tabs, dialogs, toasts, find bar, file dialog, property grid, colour
  picker's layout, lists, trees, tables, grids of cells.
- **Arrow keys, D-pad and shoulder buttons go the way they point.** So on a mirrored slider Left
  raises the value, and in a mirrored tree Left opens a branch.
- **Sideways scrolling counts from the start:** `scrollOffset().x == 0` shows the first column, which
  is at the right. Code that scrolls to the start needs no change.
- **Docking mirrors as a whole.** A saved layout keeps its order and format, so one file serves both
  directions. In `DockLayout`, `DockSide::Left` already means "before", so there it is the starting
  side. This is the one exception to "named sides stay". A drop goes where the marker shows.
  Floating windows keep their position.

### 5. What does not mirror

- **Code editor**, with its gutter and scrollbar. File paths, numbers and times keep their order.
- **Digits of a `Counter`** (its last digit stays put), the colour picker's colour area and strips.
- Compass, minimap, crosshair, world markers, touch controls and sticks: real places or real thumbs.
- **`Canvas` keeps its places** unless asked with `setMirrored(true)`. It holds HUDs, where a minimap's
  corner is a choice of the game's. What is inside its children still mirrors.
- **App-drawn widgets** are placed correctly but draw as before. New `Widget::mirrored(Rect)` gives them
  the reflected rectangle (unchanged when left to right), so it is one call for each part.
- **Pictures and icons**, but for the arrows the library draws. An app's own "back" arrow can ask: a
  new flag on `Icon` and on `Image` flips it in a right-to-left layout.
- Media controls: play and time bars usually run left to right in Arabic too. The app sets the
  direction on that part, and the guide says so.

### 6. Examples and docs

- The dashboard and editor_shell get a "Right-to-left layout" switch that works live, with their
  English texts. I will not write an Arabic translation that nobody can check.
- The Languages guide gains a chapter: the setting, the rules above, and what a custom widget must do.

## Non-goals

- Vertical writing. Choosing the direction from the system by itself.
- Mirroring movements in a theme file: `translate-x` stays a real direction. Built-in themes use none.
- Aligning each paragraph of one label by its own language.

## Compatibility

With nothing set, every place, size and key is as today, and costs no measurable time. For the release
notes: the new enum values (a `switch` over them may warn) and the new default `SlideFrom::End`.

## Testing

Written first, including:
- **a mirror test over every widget:** laid out both ways, each part, drawn box and screen reader
  rectangle must be the exact reflection of the other. The exceptions in section 5 are a list in the
  test, and a new widget that is on neither list fails it;
- the same for clicks, drags and wheel: a press at the reflected place does the same thing;
- arrow keys and D-pad in each widget that handles them itself;
- switching the direction with menus, dialogs, an edit, a drag and a scroll under way;
- a right-to-left part inside a left-to-right window, and the reverse, with their popups;
- `TextEdit`: caret, clicks, selection, wrapping and long lines against a slow, simple reference;
- dock, table and splitter layouts saved in one direction and loaded in the other;
- left to right is unchanged: the existing tests as they are, and the 5 % speed limit.

I will look at pictures of every widget and both examples, and show you the examples before the merge.

## Risk

Medium. Most of the work is wide and simple, and the mirror test covers it. The hard parts are
`TextEdit`, sideways scrolling in tables, and tab dragging; each gets its own task and review. No
native reader has judged the result, so I will add that to the list for the end.

## Left to the builder

How the direction is stored and found quickly, the helper's inner form, the names of the icon flags,
and the order of the widgets.
