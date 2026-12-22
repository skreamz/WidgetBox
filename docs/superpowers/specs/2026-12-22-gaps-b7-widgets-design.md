# Gap batch 7: widgets (design)

**Status:** for approval. **Gaps:** the batch 7 items of the v1.0 gap audit
(`docs/superpowers/notes/2026-12-20-v1-gap-audit.md`), gaps 40, 41, 46 and 47 included.

## Why

These are the widgets and widget features an app expects from a 1.0 toolkit and today has to
build itself. The examples show it:
- inventory and game_ui count clicks by hand to get a double click and a secondary click;
- media player fakes a toggle button by swapping an icon and its accessible name;
- dashboard and inventory build their own rich tooltip popups;
- three examples, and two places in the library, each write their own Ctrl-or-Cmd check.

The user's rule holds: when this batch ends, the examples carry no helper for anything listed
here.

## Goals and decisions

### 1. Button

- `Button::setContentAlign(Align)`: Start, Center or End for the icon-and-text group. The default
  stays Start, as now, so no existing layout moves.
- A trailing icon: `Button::setTrailing(Widget& child)` marks one child to be laid out after the
  text; other children stay before it. The accessible name is unchanged.
- Checkable buttons:
  - `setCheckable(bool)`, `setChecked(bool)`, `isChecked()`, and `Signal<bool> toggled`, which
    fires on user changes only, as Toggle's does;
  - the Checked widget state drives `:checked` theme rules, with a rule in every built-in theme;
  - accessibility reports checkable and checked.
- `ButtonGroup`, a small non-widget object: `add(Button&)`, `remove`, `setExclusive(bool)`
  (default true), `checked()`, and `Signal<Button*> checkedChanged`. A button removed or destroyed
  leaves the group. In an exclusive group, clicking the checked button leaves it checked.

### 2. Switch

- `Switch`, a new `detail::Toggle` subclass, so it gets Checkbox's API: `toggled`, the text, and
  keyboard and pointer handling. Its theme parts are "track" and "thumb", and the thumb slides
  with the Checked transition (instant under Reduce Motion).
- A new `AccessRole::Switch`, mapped on every platform: UIA Toggle pattern, AT-SPI toggle button,
  Android Switch, iOS switch trait, macOS switch.
- Rules in every built-in theme, and a skin example in skin_gallery.

### 3. Dates and times

- Value types:
  - `wb::Date {year, month, day}`: proleptic Gregorian, validated, compared, with weekday,
    days-in-month, add-days/months and ISO 8601 text in both directions;
  - `wb::TimeOfDay {hour, minute, second}`, the same.
  - `Date::today()` and `TimeOfDay::now()` read local time with the C library (`localtime_r` /
    `localtime_s`), not C++20 time zones, which aren't on every target compiler yet.
- `Calendar`, a month grid:
  - the selected date, and minimum and maximum dates;
  - first day of the week (default Monday), settable;
  - keyboard navigation: arrows, Page Up/Down for months, Home/End;
  - `Signal<Date> dateChanged` and `activated`;
  - accessible as a grid of named cells.
- `DateField`: a text field with a calendar popup button.
  - Typed text goes through the edit gate.
  - The format is settable, default `YYYY-MM-DD`.
  - Invalid text is shown as invalid and commits nothing.
- `TimeField`: hour, minute and optional second segments, each stepped with arrows or the wheel.
  24 h by default, 12 h settable.
- Names: month and weekday names default to English, with setters for all of them, so apps can
  localise today. Batch 11 later wires them to translatable strings.

### 4. Input dialogs

These follow the existing `showMessage` style (no blocking exec):
- `askText(Window&, title, label, initial, done(std::optional<std::string>), options)`;
- `askNumber(...)`, which gives `std::optional<double>` and has a range;
- `askChoice(...)`, a list, giving `std::optional<std::size_t>`;
- `confirm(Window&, title, text, done(bool))`.

In each:
- the field's gate (filter, maximum length, validator) disables OK while the value is invalid,
  and shows why;
- Enter accepts when OK is enabled, and Escape cancels.

### 5. Tooltips

- Rich content:
  - `Widget::setTooltip(RichTextMarkup)` uses the existing rich-text markup;
  - `Widget::setTooltipContent(std::function<std::unique_ptr<Widget>()>)` takes any widget, built
    when the tooltip opens.
  - The plain-string `setTooltip` stays.
- Programmatic: `Window::showTooltip(Widget& anchor, ...)` and `Window::hideTooltip()` become
  public, with the same placement and maximum width as hover tooltips. The private
  implementation moves behind them.
- Unchanged: still mouse and pen only for hover, and one tooltip per window.

### 6. Activation signals (gap 40)

- On `Widget`: `Signal<> activated` (Enter/Space, or a primary click when the widget takes
  input), `Signal<Vec2> doubleClicked` and `Signal<Vec2> secondaryClicked` (right click; a touch
  long press).
- They work on a plain widget with no subclass once it is made interactive
  (`setInteractive(true)` or an existing equivalent).
- `activate()` stays virtual for widgets that already override it.

### 7. Label reserve text (gap 41)

`Label::setReserveText(std::string sample)`: the label measures as wide as the wider of its text
and the sample, as `Counter::setReserveDigits` does.

### 8. Primary modifier (gap 46)

- `Modifiers::primary`, filled by the Context when it delivers a key or pointer event: Ctrl
  elsewhere, and Cmd where `appleModifiers()` is on, using the same rule as `Shortcut`.
- The library's own copies switch to it: ItemView, TextEdit and the property editors. The last
  two use an `(ctrl||super)&&!alt` variant today that ignores the Apple setting; that
  inconsistency goes away.

### 9. Text drag and drop (gap 47)

For TextField and TextEdit:
- Dropping text inserts it at the drop position through the edit gate, as one undo step. A drop
  the gate refuses changes nothing, and shows the refusal.
- Dragging a selection out: within the same widget it moves; to another widget it copies unless
  the target asks for a move.
- Read-only fields can be dragged from but not dropped on.
- Password fields never drag text out.

### 10. PropertyGrid

- A per-property editor: `PropertyDesc::editorFactory`, optional, overrides the key's editor for
  that one property.
- Refusing an edit: `PropertyMeta::validate`, a function from the new value to an optional error
  message. A refused value isn't set. The editor shows an error state and the message, and the
  edit stays open to correct or cancel. A throwing setter still cancels, as now.

## Examples

- inventory `SlotView` and game_ui `SlotTile`: activation signals, with the click counting
  removed.
- media player Like: a checkable Button.
- dashboard and inventory: rich tooltips, with their hand-made popups removed.
- scene_editor, data_views and editor_shell: `Modifiers::primary`.
- One example gains a Switch, a DateField and an input dialog where they fit naturally:
  scene_editor's settings or editor_shell's rename.
- The examples workaround audit is run again at the end of the batch.

## Addendum: gaps found by the examples audit (for approval)

Moving the examples onto this batch showed five things they still do by hand. Under the
no-workarounds rule, each one is a library gap, so it is closed in this batch:

1. **Tooltip at a spot inside a widget.** `Window::showTooltip(Widget& anchor, Rect spot,
   TooltipSide side = TooltipSide::Below)` shows the anchor's own tooltip (text, rich or
   content) at a rect in the anchor's frame, placed like a `tooltipAt` spot: below, or above,
   flipping when there is no room. Calling it again moves the tooltip, without rebuilding it.
   The dashboard's point-anchored chart card moves onto it (gap 49).
2. **A click that doesn't activate.** `Widget::setActivateOnClick(bool)`, default true. When
   false, a primary click only focuses; Enter, Space, gamepad A and the accessibility Activate
   still emit `activated`, and `doubleClicked` is unchanged (as ItemView rows already behave).
   The inventory's `focusVisible()` check goes.
3. **A child styled by its parent's state.** `Widget::setInheritedStates(WidgetState bits)`: theme
   rules match the widget as if it also had those bits of its parent's state (for example
   Checked, Hovered, Pressed). An icon inside a checkable Button then gets `Icon.heart:checked`
   rules, and media player stops swapping icon tags.
4. **Tooltips on keyboard and gamepad focus.** `Window::setTooltipOnFocus(bool)`, default false.
   When focus moves by keyboard or gamepad (`focusVisible()`), the focused widget's tooltip shows
   after the usual delay; a pointer move or a focus change hides it. The inventory drops its own
   tooltip bookkeeping.
5. **Time-of-day text.** `TimeOfDay::format(pattern)` and `TimeOfDay::parse(text, pattern)`, with
   the tokens HH, H, hh, h, mm, ss and A (AM/PM, from settable names). The dashboard's snprintf
   goes. (Durations such as media player's track length stay with gap 13.)

Also in this batch: `confirm` gains a trailing option to make Cancel the default button (the
examples' two-button questions use it), theme_switcher's Dark/Light pair becomes a ButtonGroup,
game_menu and game_ui use a Switch for their on/off settings, and media player's icon buttons get
a checked rule of their own.

## Non-goals

- A blocking dialog exec.
- Locale-aware date formats and calendars other than Gregorian (batch 11 for names).
- Time zones and date-range pickers.
- Touch hover tooltips.
- Changing Button's default alignment.

## Testing

- Unit tests for each item (tests/core: toggles, widgets, dialog, tooltip, property_grid,
  access_widgets_*, plus new date and calendar tests).
- Accessibility snapshots for Switch, Calendar and the checkable Button.
- Every example's smoke run, with the examples audit.
- The usual: g++-15, clang -Werror, the docs gate and build-asan.

## Left to the builder

- Exact names where this note doesn't fix one.
- How `setInteractive` maps onto what Widget already has.
- The calendar's drawing details within the theme system.
