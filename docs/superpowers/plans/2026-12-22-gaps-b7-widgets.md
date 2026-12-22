# Gap batch 7 (widgets) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The batch 7 widgets and widget features: checkable and aligned buttons, Switch, dates and times, input dialogs, rich and programmatic tooltips, activation signals (gap 40), Label reserve text (gap 41), `Modifiers::primary` (gap 46), text drag and drop (gap 47), PropertyGrid per-property editors and validation. The examples then move onto them.

**Architecture:** Each feature extends the existing widget, dialog, tooltip, drag-drop and property-grid code where it already lives. New widgets (Switch, Calendar, DateField, TimeField) follow the existing patterns: `detail::Toggle` for Switch, the theme parts system for drawing, and `showMessage` for the dialogs. The date and time value types are plain structs with no dependencies.

**Tech Stack:** C++23, SDL 3.4, doctest, CMake/ninja.

**Spec:** docs/superpowers/specs/2026-12-22-gaps-b7-widgets-design.md

## Global Constraints

- **Additive.** Existing tests pass unchanged. Button's default content alignment stays Start.
- **Enums and structs.** New enum values (`AccessRole::Switch`, a `Role::Switch` if one is added) and new struct fields are appended at the end.
- **Accessibility mapping.** `AccessRole::Switch` is mapped on every platform: UIA Toggle pattern, AT-SPI toggle button, Android Switch, iOS switch trait, macOS switch.
- **Themes.** Every new themed state or part (`:checked` on Button, Switch's "track" and "thumb", Calendar's parts, the field error state) has a rule in every built-in theme in `src/core/themes_builtin.cpp`.
- **Names.** Month and weekday names default to English and have setters. No locale APIs.
- **Time.** No C++20 time zones: `localtime_r`, or `localtime_s` on Windows.
- **Dialogs.** They follow `showMessage`'s pattern: no blocking exec, and `done` runs at most once.
- **Edit gate.** Every text entry path (typing, paste, drop, the dialogs' fields) goes through the edit gate (`src/core/input_gate.hpp`).
- **Signals.** UI thread only. A slot may destroy the widget that emitted.
- **No real system access.** No test reaches the session bus, the accessibility bus or the real display.
- **CI traps:**
  - no int-to-float conversion without a cast (clang `-Wimplicit-int-float-conversion`, MSVC C4244);
  - no `std::map::at` with string_view;
  - no `%zu` in SDL_Log;
  - no range-for over a member of a temporary;
  - no X11 macro names (None, Bool, Status, Success, Always) in public headers;
  - `if constexpr` for constant conditions (MSVC C4127);
  - no `[[gnu::...]]` attributes.
- **Documentation.**
  - Each public addition gets a doc comment.
  - docs/guides gets a section where a guide covers that area.
  - The release-notes list in `docs/superpowers/notes/2026-12-20-v1-gap-audit.md` gets every public change that could affect existing code (new virtuals, new members that may shadow app members, behaviour changes).
- **Commands.**
  - Build: `cmake --build build-gcc -j10`, then check its output for errors before running tests.
  - Tests: `ctest --test-dir build-gcc -R '<pattern>' --output-on-failure`.
  - New test files go into the existing CMake test lists, next to their neighbours.

## Review Focus

1. **A slot that destroys its emitter:** `doubleClicked`, `secondaryClicked`, `activated`, `toggled` or `checkedChanged`. Also a Button destroyed while in a ButtonGroup, and a group destroyed before its buttons. Expect no use after free and no stale pointer in `checked()`. Tests go in Tasks 2 and 3.
2. **Date edges:**
   - Jan 31 + 1 month gives Feb 28, or Feb 29 in a leap year;
   - Feb 29 + 1 year gives Feb 28;
   - "2026-02-30" and "2026-13-01" don't parse;
   - years outside 1–9999 are invalid;
   - a Calendar with min > max, or a selection outside the range, clamps without crashing.

   Tests go in Tasks 5 and 6.
3. **A drop the gate refuses or trims:** a full maxLength field, a filter that drops every character, or a drop onto its own selection. Expect no change (or the trimmed text), one undo step, and a field that stays usable. Tests go in Task 10.
4. **A programmatic tooltip whose anchor is destroyed, hidden or moved to another window while shown:** it hides, with no dangling anchor. A later hover tooltip still works. Tests go in Task 9.
5. **An input dialog whose window is torn down, or whose done callback opens another dialog or destroys the window:** done runs at most once and nothing crashes. Tests go in Task 8.

---

### Task 1: Primary modifier (gap 46)

**Files:** `include/widgetbox/event.hpp`, `src/core/input.cpp` (or wherever the Context delivers key and pointer events), `src/core/shortcut.cpp`. Callers to replace:
- `src/core/item_view.cpp` (about line 1146);
- `src/core/text_edit.cpp` (about line 1871);
- `src/core/property_editors.cpp` (about line 217).

New test file `tests/core/test_modifiers_primary.cpp`.

**Produces:** `struct Modifiers { bool shift = false, ctrl = false, alt = false, super = false; bool primary = false; };` (appended). The Context sets `primary` on every KeyEvent and PointerEvent it delivers, including events queued with primary unset: `ctrl` when `!appleModifiers()`, `super` when it is on. Shortcut uses the same rule; factor it into one function that both call.

- [ ] Tests first, for apple off and on:
  - a key and a pointer event delivered with Ctrl, with Cmd (super) and with neither give the right `primary`;
  - Ctrl+A in TextEdit and Ctrl+click in ItemView follow `primary`, so under apple, Cmd works and Ctrl doesn't;
  - the property editors' shortcut follows the same rule. Their old `(ctrl||super)&&!alt` is gone.
- [ ] Replace the three library copies, then run the full `ctest -R 'item_view|text_edit|property|shortcut|modifiers'`.
- [ ] Commit `feat(input): Modifiers::primary, Ctrl or Cmd by the Context's Apple setting`.

### Task 2: Activation signals (gap 40) and Label reserve text (gap 41)

**Files:** `include/widgetbox/widget.hpp`, `src/core/widget.cpp`, `src/core/input.cpp`, `include/widgetbox/widgets.hpp`, `src/core/label.cpp`. Tests `tests/core/test_widget_activation.cpp` (new), `tests/core/test_widgets.cpp`.

**Produces:**
- On Widget:
  - `Signal<> activated;`
  - `Signal<Vec2> doubleClicked;` (local position)
  - `Signal<Vec2> secondaryClicked;` (local position)
  - `Widget& setInteractive(bool)` and `bool interactive() const`.
- An interactive widget behaves like this:
  - It takes focus, and Enter or Space emit `activated`.
  - A primary click completing on it emits `activated`.
  - A Down with click count 2 emits `doubleClicked`.
  - Button 2 (right) Up inside it emits `secondaryClicked`.
  - A touch long press (the existing `kLongPressSeconds` rule) emits `secondaryClicked`, and no click follows it.
- The router's existing `activate()` virtual still runs first. Widget's default `activate()` emits `activated`. Subclasses that override `activate()` (Button, Toggle and others) also emit `activated` after their own work. Implement this as a non-virtual wrapper that the router calls, so overrides need no change.
- `Label& setReserveText(std::string sample)`: measure() is the wider of the text and the sample, under the same style and font. The height is unchanged. An empty sample clears it.

- [ ] Tests first:
  - a plain `Widget` with `setInteractive(true)`: a click gives `activated` once, a double click gives `doubleClicked` with the local position, a right click gives `secondaryClicked`, and a touch long press gives `secondaryClicked` and no `activated`;
  - Enter and Space give `activated` when it is focused;
  - a non-interactive widget emits nothing and doesn't take focus;
  - a Button click emits both `clicked` and `activated`;
  - Review Focus 1: each slot destroys the widget;
  - `setReserveText("00:00:00")` makes "1:05" measure as wide as the sample, and a longer text wins.
- [ ] Run `ctest -R 'activation|widgets|label'`. Commit `feat(widget): activated, doubleClicked and secondaryClicked; Label::setReserveText`.

### Task 3: Button features and ButtonGroup

**Files:**
- `include/widgetbox/widgets.hpp` and `src/core/widgets.cpp` (Button);
- new `include/widgetbox/button_group.hpp` and `src/core/button_group.cpp`, included from `widgetbox.hpp`;
- `src/core/themes_builtin.cpp`.

Tests: `tests/core/test_button.cpp` (new), `tests/core/test_access_widgets_basic.cpp`.

**Consumes:** `Align` (existing Start/Center/End enum; use the one Label's alignment uses).

**Produces:**
- `Button& setContentAlign(Align)` and `Align contentAlign() const`, default `Align::Start`. The icon-and-text group is placed in the content box at start, centre or end.
- `Button& setTrailing(Widget* child)`, where null clears it, and `Widget* trailing() const`. That child is laid out after the text, and the other children stay before it. If the child is removed, the mark is cleared.
- `Button& setCheckable(bool)`, `Button& setChecked(bool)`, `bool isCheckable() const`, `bool isChecked() const`, and `Signal<bool> toggled`.
  - A user activation of a checkable button flips it and emits `toggled`, then `clicked`.
  - `setChecked` emits nothing.
  - Checked sets `WidgetState::Checked`.
  - Accessibility reports checkable and checked.
- `class ButtonGroup`, non-copyable:
  - `void add(Button&)`, `void remove(Button&)`;
  - `ButtonGroup& setExclusive(bool)`, default true;
  - `Button* checked() const`;
  - `Signal<Button*> checkedChanged`.

  Exclusive behaviour:
  - Checking one unchecks the others.
  - Clicking the checked button leaves it checked, with no signal.
  - Add makes the button checkable.
  - Destruction on either side is safe. Use the Widget's existing destroy notification, or a ScopedConnection.
- Button `:checked` rules in every built-in theme, readable against the theme's normal button.

- [ ] Tests first:
  - layout positions for Start, Center and End with an icon, text and a trailing icon;
  - the default is unchanged: an existing layout test still passes;
  - checkable toggling by click, Space and the accessibility Activate;
  - `setChecked` is silent;
  - exclusive and non-exclusive groups;
  - Review Focus 1: a button destroyed in a group, and a group destroyed first;
  - the theme resolves `:checked` for each built-in theme;
  - the accessibility snapshot shows checkable and checked.
- [ ] Run `ctest -R 'button|access_widgets|theme'`. Commit `feat(button): content alignment, trailing icon, checkable buttons and ButtonGroup`.

### Task 4: Switch

**Files:**
- `include/widgetbox/widgets.hpp`, `src/core/toggles.cpp`;
- `include/widgetbox/accessibility.hpp`, `src/core/accessibility.cpp`;
- `src/native/access_map.cpp`, `src/native/access_map.hpp`, `src/native/access_map_desktop.cpp`, `src/native/access_win32.cpp`, plus the Android and iOS role tables (find them from `AccessRole::Checkbox`);
- `src/core/themes_builtin.cpp`, `examples/skin_gallery`.

Tests: `tests/core/test_toggles.cpp`, `tests/native/test_access_map*.cpp`, `tests/native/test_access_atspi.cpp`, `tests/core/test_access_widgets_basic.cpp`.

**Produces:**
- `class Switch : public detail::Toggle` with `explicit Switch(std::string text)`, `setText`, `setChecked`, `typeName() "Switch"`, and `styleParts() {"track", "thumb"}`.
  - The track is 36×20 and the thumb 16×16 with a 2 inset; then an 8 gap and the text.
  - The thumb's position animates with the Checked transition, and is instant under Reduce Motion (the existing Context setting).
- `AccessRole::Switch`, appended. Switch reports it with checkable and checked.

- [ ] Tests first:
  - a click, Space and Enter toggle it and emit `toggled`;
  - measure gives {36 + 8 + text width, max(20, text height)} plus padding;
  - the thumb rect at checked and unchecked, and mid-transition when motion is on;
  - each platform map's answer for `AccessRole::Switch`;
  - the snapshot.
- [ ] skin_gallery shows a Switch in its skin. Commit `feat(widgets): Switch and AccessRole::Switch`.

### Task 5: Date and TimeOfDay

**Files:** new `include/widgetbox/date_time.hpp` and `src/core/date_time.cpp`; new test file `tests/core/test_date_time.cpp`.

**Produces** (namespace wb):
- `struct Date { int year = 1970, month = 1, day = 1; }` with these members:
  - `bool valid() const`: year 1–9999, proleptic Gregorian;
  - `static int daysInMonth(int year, int month)`, `static bool isLeap(int year)`;
  - `int weekday() const`: 0 = Monday … 6 = Sunday;
  - `Date addDays(int) const`;
  - `Date addMonths(int) const`, which clamps the day;
  - `Date addYears(int) const`, likewise;
  - `int daysUntil(Date) const`;
  - `std::string toIso() const`: "YYYY-MM-DD";
  - `static std::optional<Date> fromIso(std::string_view)`;
  - `std::string format(std::string_view pattern) const` and `static std::optional<Date> parse(std::string_view text, std::string_view pattern)`. The tokens are YYYY, MM, M, DD, D, MMM (short month name) and MMMM (full month name). Names come from DateNames.
  - `auto operator<=>(const Date&) const = default;`
  - `static Date today()`.
- `struct TimeOfDay { int hour = 0, minute = 0, second = 0; }` with `valid()`, `toIso()` ("HH:MM:SS"), `fromIso`, `addSeconds(int)` (wraps at 24 h), `<=>`, and `static TimeOfDay now()`.
- `struct DateNames` holds `std::array<std::string, 12> months, monthsShort`, `std::array<std::string, 7> weekdays, weekdaysShort` (Monday first), and English defaults. Use `const DateNames& dateNames()` and `void setDateNames(DateNames)`, which apply process-wide on the UI thread.
- `today()` and `now()` use `localtime_r`, or `localtime_s` under `_WIN32`.

- [ ] Tests first:
  - Review Focus 2;
  - the weekday of known dates: 2000-01-01 is a Saturday, and 2026-12-22 a Tuesday;
  - an ISO round trip over 1–9999 at a stride;
  - `format` and `parse` with each token;
  - `parse` refuses trailing text;
  - names follow `setDateNames`;
  - `today()` is valid.
- [ ] Commit `feat(core): Date, TimeOfDay and date names`.

### Task 6: Calendar

**Files:** new `include/widgetbox/calendar.hpp` and `src/core/calendar.cpp`, `src/core/themes_builtin.cpp`. Tests `tests/core/test_calendar.cpp` (new), `tests/core/test_access_widgets_basic.cpp`.

**Consumes:** Task 5.

**Produces:**
- `class Calendar : public Widget` with these members:
  - `setDate(Date)` and `date()`, which hold the selection;
  - `setRange(std::optional<Date> min, std::optional<Date> max)`. A min later than the max is swapped. A selection outside the range is clamped;
  - `setFirstWeekday(int)`, 0 = Monday by default;
  - `setVisibleMonth(int year, int month)`;
  - `Signal<Date> dateChanged`, on user changes only;
  - `Signal<Date> activated`, on Enter or a click on the selected day. This is an overload separate from `Widget::activated`: name it `dateActivated` to avoid hiding it.
- Its parts are "header", "weekday", "day", "today" and "outside" (days of the next and previous months), with `:selected`, `:hover` and `:disabled` states (out of range).
- The header holds the month and year, with previous and next buttons.
- Keys:
  - the arrows move by a day or a week;
  - Page Up and Page Down move by a month, and with Shift by a year;
  - Home and End go to the first and last day of the week.
- Disabled days can't be selected by any of these.
- Accessibility: a Grid of Cells, each cell named with the full date in English names, for example "Tuesday 22 December 2026", and marked selected and disabled where they apply.

- [ ] Tests first:
  - the grid's first cell for a month under each first weekday;
  - each key, including across months and years;
  - clicks on outside days change the month;
  - range clamping and disabled days (Review Focus 2);
  - signals only on user changes;
  - the snapshot.
- [ ] Commit `feat(widgets): Calendar`.

### Task 7: DateField and TimeField

**Files:** new `include/widgetbox/date_field.hpp` and `src/core/date_field.cpp` (both fields), `src/core/themes_builtin.cpp`. New test file `tests/core/test_date_field.cpp`.

**Consumes:** Tasks 5 and 6, and TextField with its gate.

**Produces:**
- `class DateField : public Widget`, made of a TextField and a popup button. It has:
  - `setDate(std::optional<Date>)` and `std::optional<Date> date() const`;
  - `setFormat(std::string pattern)`, default "YYYY-MM-DD";
  - `setRange(min, max)`;
  - `Signal<std::optional<Date>> dateChanged`.

  Behaviour:
  - Typed text goes through the gate, with a filter for the pattern's characters.
  - On Enter or focus loss, text that parses and lies in range commits.
  - Text that doesn't parse sets the `:invalid` state and shows an invalid style, which has a theme rule. It commits nothing, and the accessibility node carries the reason as its description.
  - An empty text commits nullopt.
  - The button opens a Calendar in a Popup. Picking a day commits and closes the popup, and Escape closes it.
- `class TimeField : public Widget` has:
  - `setTime(TimeOfDay)` and `time()`;
  - `setShowSeconds(bool)`, default false;
  - `setTwelveHour(bool)`, default false, which adds an AM/PM segment;
  - `Signal<TimeOfDay> timeChanged`.

  Its segments are focusable in turn: Left and Right move between them, Up and Down or the wheel step them with wrapping, and digits type into them. It reports `AccessRole::SpinButton` per segment, or one node with the value text; the implementer may choose either.

- [ ] Tests first:
  - typing, committing and invalid input in DateField;
  - the popup picks a date, and Escape commits nothing;
  - a custom format;
  - a range;
  - TimeField: stepping with wrapping, the 12 h display of 00:30 as "12:30 AM", and typed digits;
  - the accessibility names.
- [ ] Commit `feat(widgets): DateField and TimeField`.

### Task 8: Input dialogs

**Files:** `include/widgetbox/dialog.hpp`, `src/core/dialog.cpp`. Test file `tests/core/test_dialog.cpp`.

**Produces** (free functions, next to showMessage):
- A `struct InputOptions`:
  - `std::size_t maxLength = 0`;
  - `std::function<bool(char32_t)> filter`;
  - `std::function<std::optional<std::string>(std::string_view)> validate`, which returns an error message;
  - `std::string okText = "OK"`, `std::string cancelText = "Cancel"`.
- `Dialog& askText(Window&, std::string title, std::string label, std::string initial, std::function<void(std::optional<std::string>)> done, InputOptions = {})`.
- `Dialog& askNumber(Window&, std::string title, std::string label, double initial, double min, double max, std::function<void(std::optional<double>)> done, InputOptions = {})`, which uses the existing NumberField.
- `Dialog& askChoice(Window&, std::string title, std::string label, std::vector<std::string> items, std::size_t initial, std::function<void(std::optional<std::size_t>)> done)`.
- `Dialog& confirm(Window&, std::string title, std::string text, std::function<void(bool)> done, std::string yesText = "OK", std::string noText = "Cancel")`.

Behaviour in each:
- OK is disabled while the value is invalid, and the error shows under the field.
- Enter accepts while OK is enabled, and Escape cancels.
- The field takes focus on open.
- `done` runs at most once.
- Teardown follows showMessage's rule for a dialog that never opened, or one removed with its window.

- [ ] Tests first:
  - each dialog's accept and cancel;
  - the validator disables OK and shows its message;
  - maxLength and the filter apply to typing and paste;
  - Enter on a disabled OK does nothing;
  - Review Focus 5.
- [ ] Commit `feat(dialog): askText, askNumber, askChoice and confirm`.

### Task 9: Rich and programmatic tooltips

**Files:** `include/widgetbox/widget.hpp`, `include/widgetbox/context.hpp`, `src/core/popup.cpp` (the tooltip code, about line 440). Test file `tests/core/test_tooltip.cpp`.

**Produces:**
- `Widget& setTooltip(RichText)`, a rich tooltip. Plain `setTooltip(std::string)` stays, and setting either replaces the other.
- `Widget& setTooltipContent(std::function<std::unique_ptr<Widget>()> make)`. It is built each time the tooltip opens and destroyed when it hides. An empty function clears it.
- Precedence: tooltipAt spot, then content, then rich, then plain.
- `Window::showTooltip(Widget& anchor)` shows the anchor's tooltip, with any of the three kinds, at once, with hover placement and `kTooltipMaxWidth`. `Window::showTooltip(Widget& anchor, std::string text)` shows the given text. `Window::hideTooltip()` becomes public; it runs no user code, as now.
- A programmatic tooltip stays until hideTooltip, a hover change to another tooltip, or the anchor being destroyed, hidden or moved to another window (Review Focus 4).

- [ ] Tests first:
  - a rich tooltip's spans render; the test reads the popup's Label rich text;
  - the content factory runs once per open, and its widget is gone after hide;
  - precedence;
  - showTooltip without hover, then hideTooltip;
  - Review Focus 4;
  - touch still never shows a hover tooltip.
- [ ] Commit `feat(tooltip): rich and widget tooltips, public showTooltip and hideTooltip`.

### Task 10: Text drag and drop (gap 47)

**Files:**
- `src/core/text_field.cpp` (about line 561) and `include/widgetbox/text_field.hpp`;
- `src/core/text_edit.cpp` and `include/widgetbox/text_edit.hpp`;
- `src/core/input_gate.*`;
- `include/widgetbox/drag_drop.hpp`, read for the session rules.

Test file `tests/core/test_text_drag_drop.cpp` (new).

**Consumes:** the existing drag session: `Widget::setDragSource`, `setDropHandler`, the protected `startDrag`, `dragOver`, `dragLeave` and `drop`, plus `DropAction` and `DragData` text.

**Produces:**
- A press inside the selection that moves past the drag threshold starts a text drag. Elsewhere, a press still selects as now.
  - The allowed actions are Move and Copy, and the data is the selected text.
  - Password fields never start one.
  - Read-only fields allow Copy only.
- As a target, the field shows a caret at the drop position while dragging over it, accepts text data, and refuses it when the field is read-only or disabled.
  - The drop inserts through the gate as one undo step. A refused drop changes nothing and shows the refusal state that typing shows.
  - Within the same widget, the action is a move unless Copy is proposed, which Ctrl does, or Option under apple. A drop inside the dragged selection does nothing.
  - From another widget, the action is Copy unless the source only allows Move.
  - After a Move to another widget, the source deletes its selection as one undo step in its own history.
- TextField and TextEdit share this through one detail helper. Don't duplicate it.

- [ ] Tests first:
  - a move within a TextField and a TextEdit, with one undo step that restores both ends;
  - a copy between two fields;
  - a password field doesn't drag;
  - read-only: a drag out copies, and a drop is refused;
  - Review Focus 3;
  - Escape cancels the drag with no change.
- [ ] Commit `feat(text): drag and drop for TextField and TextEdit through the edit gate`.

### Task 11: PropertyGrid editorFactory and validate

**Files:** `include/widgetbox/property.hpp` (PropertyMeta about line 64, PropertyDesc about line 103), `include/widgetbox/property_grid.hpp`, `src/core/property_grid.cpp`, `src/core/property_edit.cpp`, `src/core/property_editors.cpp`. Test file `tests/core/test_property_grid.cpp`.

**Produces:**
- `PropertyDesc::editorFactory`, appended: `std::shared_ptr<const PropertyEditorFactory>`. When it is set, it is used for that row in place of the `editor` key or the type's editor.
- `PropertyMeta::validate`, appended: `std::function<std::optional<std::string>(const PropertyValue&)>`.
  - A non-empty answer refuses the value, so `set` isn't called.
  - The editor takes the `:invalid` state, which has a theme rule, and shows the message as an inline note under the row and as the accessibility description.
  - The edit stays open, and Escape reverts it.
  - A throwing setter still cancels, as now.
  - For multi-object rows, the validator runs once per value, not once per object.

- [ ] Tests first:
  - a per-row factory overrides the key;
  - a validator refuses a value and `set` isn't called;
  - the message shows, and a corrected value commits;
  - Escape reverts;
  - a throwing setter still cancels;
  - array elements and children honour both fields.
- [ ] Commit `feat(property-grid): per-property editors and validation`.

### Task 12: Examples, guides and the audit

**Files (examples):**
- inventory: `examples/inventory/widgets.hpp` lines 25–60 and `screen.cpp` lines 434–470;
- game_ui: `examples/game_ui/inventory_screen.cpp`, about line 49;
- dashboard: `examples/dashboard/main.cpp`, lines 582–600;
- media_player: `examples/media_player/player.cpp`, lines 135–144 and about line 854;
- scene_editor: `examples/scene_editor/scene_view.cpp`, about line 320;
- data_views: `examples/data_views/main.cpp`, about line 484;
- editor_shell: `examples/editor_shell/main.cpp`, about line 1534.

**Files (docs):** docs/guides (widgets, dialogs, input, property grid) and the gap audit note.

- [ ] Examples:
  - inventory SlotView and game_ui SlotTile use `setInteractive`, `doubleClicked` and `secondaryClicked`, and their click counting is deleted;
  - media_player's Like is a checkable Button;
  - dashboard and inventory use `setTooltipContent` or a rich `setTooltip`, and their hand-made popups are deleted;
  - scene_editor, data_views and editor_shell use `Modifiers::primary`;
  - editor_shell's settings gain a Switch and a DateField where one fits, and its rename uses `askText` with a validator.
- [ ] Run every example's smoke test: `ctest -R 'example|smoke'`.
- [ ] Re-run the examples workaround audit:
  - grep the examples for click counting, `ctrl ||`, `super`, hand-built tooltip popups and icon-swapping toggles;
  - record the result in the gap audit note, and mark gaps 40, 41, 46 and 47 done there;
  - add the release-notes items, such as the new Widget members that can shadow app members (`activated`, `doubleClicked`, `secondaryClicked`, `setInteractive`, `interactive`) and the new `Modifiers` field.
- [ ] Commit `docs+examples: move the examples onto batch 7, guides and release notes`.
