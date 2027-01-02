# Editing widgets and file dialogs

WidgetBox has the widgets an inspector and a desktop tool edit values with, each usable on its own:

- `NumberField` and `DragLabel` (`<widgetbox/number_field.hpp>`): Unity-style numeric drag fields.
- `ComboBox` (`<widgetbox/combo_box.hpp>`): an editable drop-down.
- `ColorPicker` and `ColorButton` (`<widgetbox/color_picker.hpp>`), with `ColorF` (`<widgetbox/color.hpp>`).
- Form additions:
  - `TextField::setPassword`;
  - text input rules for `TextField` and `TextEdit` (a max length, character filters, validators) and read-only, an edit menu, keyboard kinds and Enter actions for `TextField` (`<widgetbox/input_filter.hpp>`, `<widgetbox/text_field.hpp>`);
  - `Checkbox::setIndeterminate` and `ProgressBar::setIndeterminate`;
  - `Slider::setOrientation`, its edits and its spoken value;
  - `TextField::committed`, a finished edit;
  - entries the user can't pick in a `Dropdown`, a `ComboBox`, a `TabBar`, a list or a tree;
  - movable and resizable dialogs (`Dialog::setMovable`, `setResizable`);
  - message and input dialogs: `showMessage`, `askText`, `askNumber`, `askChoice` and `confirm` (`<widgetbox/dialog.hpp>`);
  - Button content alignment, a trailing icon, checkable buttons and `ButtonGroup` (`<widgetbox/widgets.hpp>`, `<widgetbox/button_group.hpp>`);
  - `Switch`, an on/off switch (`<widgetbox/widgets.hpp>`);
  - dates and times: `Date`, `TimeOfDay` and month and weekday names (`<widgetbox/date_time.hpp>`), the `Calendar` month grid (`<widgetbox/calendar.hpp>`), and the `DateField` and `TimeField` entries (`<widgetbox/date_field.hpp>`).
- Table column ids and saved table layouts: `TableColumn::id`, `TableView::layoutState` and `restoreLayoutState` (`<widgetbox/table_view.hpp>`).
- Moving rows: `StringListModel::move` and `moveRows`, `TreeStore::moveItems` and `ListModel::rowsMoved` (`<widgetbox/item_model.hpp>`).
- Rows of different heights: `setRowHeights` and `setRowSizing` on `ListView`, `TreeView` and `TableView` (`<widgetbox/item_view.hpp>`).
- File dialogs drawn by WidgetBox (`<widgetbox/file_dialog.hpp>`) over a `FileSystem` adapter (`<widgetbox/file_system.hpp>`), and lexical path helpers (`<widgetbox/path.hpp>`).

All of it lives in `widgetbox::core`. The two exceptions are `wb::sdl3::FileSystem` and `wb::App::fileSystem()`, which call SDL and live in `widgetbox::sdl3`. The `widgetbox_editor_shell` example shows them in its inspector and in File > Open... and Save As.... The property grid that builds inspectors from these widgets, with multi-object editing, arrays, custom editors and undo: see the [inspector guide](inspector.md).

The theme parts of every widget here are in the [theming guide](theming.md), section 2.

## 1. Edit sessions

`NumberField` (and a `DragLabel` scrubbing it), `ColorPicker` and `ColorButton` report one gesture as one session:

1. `editBegun`;
2. any number of value signals (`valueChanged`, `colorChanged`);
3. `editEnded(bool committed)`.

A scrub, a typed entry, a colour drag and a ColorButton's popup are each one session, so a host makes one undo entry per session. Sessions never nest: a hex or channel entry still typed when a colour drag starts is committed first, as its own session, and the step keys do nothing while a field is being scrubbed. `editing()` on each of the three is true while a session is open.

`ComboBox` has no sessions. It reports `committed(text)` (after `itemChosen(index)` when a row was chosen), which is a one-shot edit: one undo entry. Escape cancels a session: the widget restores the value it had at `editBegun`, emits the value signal with it, and ends with `editEnded(false)`.

Every signal is emitted after the widget's state is updated. If a handler throws, the exception propagates and the session stays open. The next release, Escape or blur ends it, once.

```cpp
auto& x = form.add<wb::NumberField>(0.0);
x.setPrefix("X");
double before = 0;
x.onEditBegun([&] { before = x.value(); })
 .onValueChanged([&](double v) { object.x = v; })  // a live preview
 .onEditEnded([&](bool committed) {
     if (!committed || x.value() == before) return;
     const double after = x.value();
     history.push("Move X", [&, after] { object.x = after; x.setValue(after); },
                  [&, b = before] { object.x = b; x.setValue(b); });
 });
```

A `Slider` reports its edits with the same names, and its value signal is `changed`:

```cpp
float before = 0;
volume.onEditBegun([&] { before = volume.value(); })
    .onEditEnded([&](bool committed) {
        if (!committed || volume.value() == before) return;
        history.push("Change Volume", [&, after = volume.value()] { volume.setValue(after); },
                     [&, b = before] { volume.setValue(b); });
    });
```

- A drag is one edit, from the press to the release. So is a press that changes nothing, so compare the values as above. Each key press or screen reader step that changes the value is an edit too.
- Escape during a drag puts the old value back (`changed`, then `editEnded(false)`) and goes no further, so a dialog around the slider stays open. A gamepad's buttons don't do this.
- A slider that is hidden or disabled during a drag keeps the value it reached and ends with `editEnded(true)`.

Setters such as `setValue` and `setColor` emit nothing. They never open a session, so code that applies an undo does not record a new one.

## 2. NumberField and DragLabel

A `NumberField` is a `TextField` that shows a number.

Its value is a `double` that is always finite and always inside `[minimum(), maximum()]` (default: unbounded).

- `setInteger(true)` rounds every value and limits the range to plus or minus 2^53.
- `setStep(s)` snaps values to `minimum + k * s` (or to `k * s` when there is no minimum).
- `setDecimals(n)` (default 3, at most 9) sets how many decimals are shown, with trailing zeros trimmed.
- `setPrefix("X")` draws a short label inside the field, and `setSuffix("px")` one at its end, such as a unit. They are not part of the text: the user can't select, copy or type over them, and `text()` leaves them out. A pasted "12 px" gives 12. Screen readers hear the suffix in the field's description.
- `setMixed(true)` shows an empty field with an em dash placeholder, for several objects that hold different values.

With a finite range, the part `fill` draws the value's fraction under the text, as Blender's sliders do.

### Scrubbing and its speeds

While the field is not focused, dragging it sideways changes the value. A press shows the `ResizeH` cursor and does not focus the field. Moving more than `kDragThreshold` (4 units) horizontally starts a session, and the value follows `start + dx * speed * multiplier`:

| Speed, per layout unit | Used when |
|---|---|
| `dragSpeed()` | it was set (greater than 0) |
| `step * 0.25` | there is a step |
| `(max - min) / 400` | the range is finite |
| `max(abs(start), 1) * 0.01` | otherwise |

The multiplier is 10 with Shift held and 0.1 with Alt, read on each move. The value is rounded, snapped and clamped on every move.

- **Release:** commits the session.
- **Escape:** restores the start value and ends the session uncommitted.
- **Release without dragging:** focuses the field and selects its text for typing.

The pointer is captured, so a scrub keeps working outside the window. The pointer is never warped, so a scrub has no endless mode.

If the window drops the capture (the field is hidden, disabled or moved), the field keeps the value it reached. It then emits `editEnded(true)` from `afterLayout()`.

On touch, a drag is a scrub only when its horizontal travel passes the threshold and exceeds its vertical travel. Any other drag is left to an enclosing `ScrollArea`, which pans. A tap focuses the field for typing.

A `DragLabel` scrubs its target field from a label beside it, as Unity's inspector does:

```cpp
auto& rotation = grid.add<wb::NumberField>(0.0);
rotation.setRange(-360, 360).setDragSpeed(1);
grid.add<wb::DragLabel>("Rotation", &rotation);
```

The label's session starts only once its drag passes the threshold, so a click emits nothing and only focuses the target. Escape during its scrub ends the session uncommitted. While the label scrubs, it owns the field: a press on the field is ignored, and Up, Down, PageUp and PageDown are consumed and do nothing.

`beginScrub()`, `scrubBy(dx, mods)` and `endScrub(commit)` are public, so a host can scrub a field from handles of its own.

### Number text

A focused field is an ordinary text field.

- **Enter, Tab-away or blur:** evaluates the text. Expressions are allowed: `+ - * /`, parentheses, spaces, and one sign per operand (`2*-3` is accepted; `--5` and `+-5` are refused).
  - When the result differs from the value, it is one session.
  - Text that does not evaluate reverts with no signal. That includes an empty entry, a division by zero, a non-finite result and nesting past 64 levels.
- **Escape:** reverts an edited entry and is consumed. Otherwise it bubbles, so a dialog closes.
- **What can be typed:** only the characters an expression can hold: digits, `.`, `,` and the region's decimal separator, `+ - * /`, parentheses, spaces, and `e` or `E` for an exponent (`1,5e2` is 150). Any other typed character is refused and fires `rejected`; a paste keeps only those characters. The field's filter comes first and an app's `setInputFilter` narrows it (a character must pass both), so `setInputFilter(wb::InputFilter::digits())` leaves only digits. `setMaxLength` and `setValidator` work on typed and pasted text as on any TextField. The step keys, scrubbing and the accessibility Increment and Decrement set the value directly and skip those checks: they only produce in-range values. The range is still applied when the entry is committed, so a property grid's numeric rows, which are NumberFields, get the same rules with no setup.
- **Up and Down:** step by `step()` (1 without a step). PageUp and PageDown step by ten of those. Each press is a session.
- **The wheel:** not used, so an inspector scrolls.

Numbers are parsed and written without the C locale, by integer arithmetic. The text shows the decimal separator of `Context::region()` (`.` by default), also when the region changes while the field shows: the value, a typed entry and the undo history stay as they are, and no signal is emitted. Typed text may use `.`, `,` or the region's separator in every region, so `0,5` is always 0.5. Text for a file or for code (`propertyValueToText`) always has the `.`. `1e400`, `nan` and garbage are refused. Values from 1e15 up are shown as `m.mmmmme+N`. A field never holds NaN or infinity.

## 3. ComboBox

A `ComboBox` is a `TextField` with a drop-down list of items:

```cpp
auto& layer = form.add<wb::ComboBox>(
    std::vector<std::string>{"Default", "Enemy", "Player", "UI", "Water"}, "Default");
layer.setCustomTextAllowed(false);
layer.onItemChosen([](std::size_t i) { /* a row was chosen */ })
     .onCommit([](const std::string& text) { /* the text was committed */ });
```

**The list.** The list is a `ListView` (typeName `ComboList`) in a popup below the field, as wide as the field and at most 10 rows high. Focus never leaves the field while the list shows.

**Filters.** Typing filters the list. `setFilter` picks the filter:

- `ComboFilter::Contains` (the default): the items that contain the text.
- `ComboFilter::Prefix`: the items that start with the text.
- `ComboFilter::ShowAll`: every item.

Matching is ASCII case-insensitive. Typing opens the list when an item matches and closes it when none does, and it never highlights a row.

**Keys.**

- **Down, Alt+Down, F4 or a click on the arrow:** opens the list unfiltered, with the current item's row highlighted (else the first row).
- **Up and Down, while the list is open:** move the highlight. Down with nothing highlighted highlights the first row.
- **Enter on a highlighted row, or a click on a row:** chooses that row. The text becomes the item, the list closes, and the box emits `itemChosen(index)`, then `committed(text)`. A chosen item skips the text input rules (filter, max length, validator): the items are the app's own.
- **Escape:** closes the list. A second Escape bubbles, so a dialog closes.

So "type `pl`, Down, Enter" picks "Player" from the items above.

**Commit rules.**

- Enter with nothing highlighted, Tab-away and blur commit the typed text. `committed` is emitted only when the text changed since the last commit.
- Text set from code (`setText`, `setCurrentIndex`) emits nothing and becomes the new baseline. Only in a handler of the box's own `changed` or `rejected` is it part of the user's edit, as in any text field (section 5, "A finished edit").
- With `setCustomTextAllowed(false)`, committing text that is not an enabled item (exact, case-sensitive) reverts to the last committed text and emits nothing.

## 4. Colours

### The model: ColorF and HDR

A picker's value is a `wb::ColorF { float r, g, b, a; }`. It holds sRGB-encoded floats with straight (not premultiplied) alpha. Components are 0 or more, and above 1 only for HDR colours. Alpha is in `[0, 1]`.

- `ColorF::from(Color)` and `toColor()` convert to and from 8-bit colour. `toColor()` clamps and rounds.
- `toHsv` and `fromHsv` convert to and from `Hsv` (h in `[0, 360)`, s and v in `[0, 1]`).
- `parseHexColor` reads `#RGB`, `#RGBA`, `#RRGGBB` and `#RRGGBBAA`, with the `#` optional and the digits in any case.
- `formatHexColor` writes upper case hex.

With `setHdr(true)`, the picker shows an Intensity field in stops, from -10 to 10. The controls edit the base colour, which is the value divided by 2^intensity. The intensity is log2 of the largest channel when that is above 1, else 0. So `setColor({4, 2, 1})` shows `{1, 0.5, 0.25}` at intensity 2.

The picker keeps its own hue while the colour is grey or black, so dragging to black and back keeps the hue.

### ColorPicker

The picker is a composite:

- a saturation-value area (`ColorArea`);
- a hue strip and an alpha strip (`ColorStrip`, tagged `hue` and `alpha`);
- the old and new previews (a click on the old one restores it);
- a hex field;
- an RGB/HSV mode drop-down;
- channel `NumberField`s, whose letters are `DragLabel`s you can scrub;
- the host's swatches (`setSwatches`).

A drag in the area or a strip is one session. The arrow keys move the focused area (S and V by 0.01, with Shift 0.1) or strip, and each press is a session. Each channel field's own session is forwarded as the picker's. No eyedropper is provided, because no platform call reads the screen.

In a right-to-left layout the rows start at the right. The area and the strips are scales of their own and are not turned: their gradients, clicks and arrow keys are the same in both layouts.

### ColorButton

A `ColorButton` is a swatch that opens a `ColorPicker` in a popup below it. A translucent colour shows its first half (the right one in a right-to-left layout) opaque and the other over a checkerboard.

The popup is one session. The first change emits `editBegun`, and every change emits `colorChanged`, so the edit previews live.

- **Commit:** a press outside the popup, the button again, Enter, or `close(true)` commits with `editEnded(true)`.
- **Cancel:** Escape, Back, gamepad B or `close(false)` restore the colour the popup opened with and end with `editEnded(false)`.
- **No change:** closing the popup without a change emits nothing. The picker's own sub-sessions never end the button's session.

**Escape cancels the whole colour edit, uncommitted sub-field text included.** The window closes the topmost dismissible popup before any focused control sees the key (`Popup::dismissByKey`). So Escape while you type in the hex field or a channel field does not just revert that field: it closes the popup and restores the colour from when the popup opened. Escape during a drag in the area or a strip cancels only that drag, because the window cancels pointer gestures first.

`setMixed(true)` draws a diagonal hatch, for several objects with different colours, until a colour is set.

A gamepad can open the popup and pick a swatch, but it cannot move the area's marker.

## 5. Form additions

- **Password fields.** `TextField::setPassword(true)` shows one bullet per character and makes Copy and Cut copy nothing. A double click selects all. `text()` still returns the real text. The field asks the platform for a password keyboard (`TextInputKind::Password` in `textInputOptions()`), which on phones turns off the IME, autocorrect and suggestions.
- **Indeterminate Checkbox.** `Checkbox::setIndeterminate(true)` draws the part `mixed`, a dash, for a boolean shared by objects that differ. Activating the box checks it.
- **Indeterminate ProgressBar.** `ProgressBar::setIndeterminate(true)` sweeps a segment across the track. It repaints from a timer that runs only while the bar is shown.
- **Text that wraps beside its box.** `setWrap(true)` on a `Checkbox`, `Radio` or `Switch` breaks a long text into lines, and the widget grows with them. The box stays beside the first line.
- **Spoken slider values.** `Slider::setValueText(fn)` says what a screen reader hears in place of the number, such as "50 percent" or "Medium" ([accessibility guide](accessibility.md), section 4).
- **Vertical Slider.** `Slider::setOrientation(wb::Orientation::Vertical)` puts the minimum at the bottom. Up and Down step the value.
- **Movable and resizable dialogs.**
  - `Dialog::setMovable(true)` moves the card by its title.
  - `setResizable(true)` resizes the card by its edges and corners, with a grip (part `grip`) at the bottom-right corner (the bottom-left one in a right-to-left layout).
  - `setCardSize` and `resetPlacement` set the size and the placement from code.
  - Escape during a move or resize restores the card.

### Message and input dialogs

`<widgetbox/dialog.hpp>` has five functions that build a `Dialog` in a window's overlay, open it and return it. None of them blocks: the answer arrives through `done`.

```cpp
wb::showMessage(win, "Save?", "Save the changes?", {{"No", 0}, {"Yes", 1}},
                [](int r) { if (r == 1) save(); });
wb::confirm(win, "Delete", "Delete the file?", [](bool yes) { if (yes) remove(); },
            "Delete", "Keep");
wb::askText(win, "Rename", "Name:", current, [](std::optional<std::string> name) {
    if (name) rename(*name);
}, {.maxLength = 64, .validate = [](std::string_view s) -> std::optional<std::string> {
        if (s.empty()) return "A name is needed";
        return std::nullopt;
    }});
wb::askNumber(win, "Grid", "Cell size:", 16, 1, 256, [](std::optional<double> v) { if (v) setCell(*v); });
wb::askChoice(win, "Layer", "Move to:", {"Background", "Props", "Lights"}, 0,
              [](std::optional<std::size_t> i) { if (i) moveTo(*i); });
```

- **showMessage** shows a wrapping text and one button per `{text, result}` pair. The last button is the default: it takes focus and Enter clicks it. `done` gets the clicked button's result, or `Dialog::Rejected` for Escape, Back or gamepad B.
- **confirm** is `showMessage` with a no and a yes button (by default the built-in "Cancel" and "OK"). The yes button is the default, unless the last argument is `ConfirmDefault::No`: then the no button takes focus and Enter presses it, for a destructive question such as "Discard unsaved changes?". `done` gets true for yes, false for anything else.

```cpp
wb::confirm(win, "Discard", "Discard unsaved changes?", [&](bool yes) { if (yes) discard(); },
            "Discard", "Cancel", wb::ConfirmDefault::No);
```
- **askText** shows a `TextField`, **askNumber** a `NumberField` with a range, and **askChoice** a single-selection `ListView` (min(items, 8) rows tall, at least 2). `done` gets the value, or `std::nullopt` on cancel.
- **Validity.** OK is disabled while the value is invalid, and Enter then does nothing:
  - askText: `InputOptions::validate` returns a message. It runs on the initial text and after every edit.
  - askNumber: the text does not evaluate (the field takes expressions: "4*5" is 20) or is outside the range; then `validate`, if set.
  - askChoice: no row is selected (always, for an empty list).

  For askText and askNumber the message shows in red under the field, on a line that is kept one line tall while empty so the field doesn't move (a Label tagged `dialog-error`), and the field gets the `:invalid` look with the message as its accessible description.
- **Options.** `InputOptions::maxLength` and `filter` go through the field's edit gate, so they apply to typing and paste alike (askNumber ignores `filter`: NumberField has its own). `okText` and `cancelText` name the buttons; an empty one is the built-in "OK" or "Cancel" (askChoice takes `InputOptions` for these two only). For askNumber, `validate` gets the field's text (a typed expression such as "4*5", or the shown value as displayed), not the parsed number.
- **Language.** The built-in button texts and askNumber's messages come from `Context::strings` and follow a change while the dialog is open ([languages guide](languages.md)). Texts you pass stay as they are, but a message of `validate` that shows is asked for again: change your own texts before you call `setStrings`.
- **Keys.** The field takes focus when the dialog opens (askText selects the initial text). Enter accepts while OK is enabled. In askChoice, Enter, a double click or a double tap on a row picks that row. Escape cancels at once, even with a typed number entry (a plain NumberField would revert the entry first).
- **Lifetime.** `done` runs at most once, then the dialog removes itself, so `done` may open another dialog or destroy the window. Hiding or removing an open dialog answers as a cancel (`Dialog::Rejected`, `std::nullopt` or false). On removal that runs inside the teardown, so `done` must not throw. Destroying the window or the Context answers nothing. A dialog that cannot open (a hidden overlay, a window being torn down) is removed on the next update, and `done` never runs.

The `widgetbox_editor_shell` example's Edit > Rename (F2) needs no dialog: it edits the object's row in the Hierarchy ([Editing rows and cells in place](#editing-rows-and-cells-in-place)), and the model refuses an empty name and another object's. Its inspector's Name field refuses the same names through the property grid's validator ([inspector guide](inspector.md), section 5, "Refusing an edit").

### Buttons: alignment, trailing icons, checkable buttons and groups

- **Content alignment.** A Button lays its icons and text out as one group. `setContentAlign(wb::Align::Center)` centres the group in a button wider than it (a stretched toolbar or form button), and `Align::End` puts it flush right (flush left in a right-to-left layout). The default, `Align::Start`, is the layout Button always had. Alignment never changes the measured size; a group wider than the button stands as with `Start` and the text elides.
- **Trailing icon.** `setTrailing(&child)` marks one child, already added to the button, to go after the text: a drop-down chevron, a shortcut badge, an external-link mark. The other children stay before the text. `setTrailing(nullptr)` clears the mark, and so does removing or moving the child. The accessible name is still the text.
- **Checkable buttons.** `setCheckable(true)` turns a Button into a toggle button, such as a Like or Mute button:
  - a click, Enter, Space, gamepad A or the screen reader's Activate flips it and emits `toggled(bool)`, then `clicked`, then `activated`;
  - `setChecked(bool)` sets it from code and emits no `toggled`;
  - the Checked state drives the theme's `Button:checked` rules (in the built-in themes a primary-tinted background and a primary border; a `primary` or `danger` button darkens its own colour 30% toward black and keeps its border; hover and press still tint it);
  - screen readers hear a toggle button with its on or off state.

  Every Button also emits the `activated`, `doubleClicked` and `secondaryClicked` signals that any widget can have ([gestures guide](gestures.md), "Activation signals").

  ```cpp
  auto& like = row.add<wb::Button>("Like");
  like.add<wb::Image>(heartIcon);
  like.setCheckable(true);
  like.toggled.connect([&](bool on) { track.setLiked(on); });
  ```
- **ButtonGroup** (`<widgetbox/button_group.hpp>`) ties checkable buttons together, for a segmented control or a toolbar's mode buttons. It is not a widget, so the buttons stay where they are in the tree.
  - `add(button)` makes the button checkable; `remove(button)` takes it out.
  - Exclusive by default: checking one unchecks the others, and clicking the checked one leaves it checked. `setExclusive(false)` lets each button toggle on its own.
  - A user click in an exclusive group goes as with Radio: `toggled(false)` on the button the group unchecked, `toggled(true)` on the clicked one, then the group's `checkedChanged`, then `clicked`. `setChecked` from code emits no `toggled`.
  - `checked()` is the checked button, or null.
  - `checkedChanged(Button*)` fires with `checked()` whenever a button of the group is checked or unchecked, by the user or by `setChecked`, so one slot on the group follows both.
  - A button that is destroyed leaves the group, and a group destroyed first leaves its buttons working on their own. A button joins one group at a time.

  ```cpp
  wb::ButtonGroup modes;  // lives as long as the screen, beside the widgets
  for (const char* name : {"Move", "Rotate", "Scale"}) modes.add(bar.add<wb::Button>(name));
  modes.buttons()[0]->setChecked(true);
  modes.checkedChanged.connect([&](wb::Button* b) { if (b) setTool(b->text()); });
  ```

  The `widgetbox_media_player` example's Like and Mute are checkable buttons, and its sidebar and phone tab bar are ButtonGroups with the current page's button checked; the `widgetbox_dashboard` sidebar is one too.

### Switch

`Switch` is an on/off switch for a setting that applies at once, such as Wi-Fi or Music. It has Checkbox's API: `checked()`, `setChecked` (no signal), `text()`, `setText` and `toggled(bool)`.

- A click, Enter, Space, gamepad A or the screen reader's Activate flips it and emits `toggled`.
- It draws a 36 x 20 track (part `track`), a 16 x 16 thumb (part `thumb`) inset 2 in it, an 8 gap, then the text. It measures {36 + 8 + text width, max(20, text height)} plus the padding.
- The thumb slides each time it flips, over the `thumb` part's `transition` time and ease, from wherever it is: a flip mid-slide reverses from there, and hover, press or a theme change does not disturb it. It moves at once under Reduce Motion (`Context::reducedMotion()`) or with no transition. `thumbRect()` is where it is now.
- In the built-in themes the track is the border colour, and the primary colour while on; the thumb is white with a shadow.
- Screen readers hear a switch with its on or off state (`AccessRole::Switch`): AT-SPI's toggle button, AppKit's `AXSwitch` subrole, Android's `Switch` class, the Windows "toggle switch" (a Button with the Toggle pattern) and, from iOS 17, the toggle button trait.

```cpp
auto& music = settings.add<wb::Switch>("Music");
music.setChecked(prefs.music);
music.onToggle([&](bool on) { prefs.music = on; audio.setMusic(on); });
```

In the `widgetbox_editor_shell` example's inspector, Active is a Switch: a custom property-grid editor ([inspector guide](inspector.md), section 5).

### Dropdown: typing, and entries the user can't pick

**Typing.** A letter from A to Z or a digit goes to the next entry that starts with it. Several typed within a second count as one beginning, and the same letter again goes on to the next match. On a closed `Dropdown` with the focus it opens the list at the match. Nothing is chosen until Enter, so `changed` doesn't fire for every letter.

A letter that no entry starts with leaves a closed `Dropdown` alone and goes on to your shortcuts. With Ctrl, Alt or the Super key it always does. Other letters, such as é or Ж, don't count, in lists and trees too.

**Disabled entries.** One entry can be out of reach while the others work:

```cpp
size.setItemEnabled(2, false);  // a Dropdown or a ComboBox
tabs.setTab(1, {.text = "Preview", .tooltip = "Save the file first", .enabled = false});  // a TabBar
```

- It is drawn muted, and screen readers say that it is disabled. The user can't choose it, and keys and typing pass over it. A disabled tab can't be closed or dragged either, and its tooltip still shows: say there why it is off. `setTab` replaces the whole tab, so give its icon and close button again too.
- Your code can still select one, and one that is selected stays so when you disable it.
- `setItems` enables every entry again. In a `TabView`, use `setPageInfo`. The tabs of a `DockSpace` are always enabled.
- In a `ComboBox`, the name of a disabled item typed by the user is custom text. With `setCustomTextAllowed(false)` the field goes back to its last text.

For rows of lists, trees and tables, see [Disabled rows](#disabled-rows).

### Dates and the Calendar

`Date` (`{year, month, day}`) and `TimeOfDay` (`{hour, minute, second}`) are plain values in `<widgetbox/date_time.hpp>`, with no time zone. `valid()` checks them; a Date does weekday (0 = Monday), `addDays`, `addMonths` and `addYears` (clamped to the month's length: January 31 + 1 month is February 28 or 29), `daysUntil`, ISO text (`toIso`, `fromIso`) and patterns such as `"D MMMM YYYY"` (`format`, `parse`). `Date::today()` and `TimeOfDay::now()` read the local clock. Month, weekday and AM/PM names are English until `setDateNames` replaces them for the whole process. `DateNames::monthsInDate` holds month names as they stand beside a day, for a language that has a form of its own there (Polish "maj", but "24 maja"). Widgets that already show take new names at the next `Context::setStrings`, or `setRegion` with another region.

A `TimeOfDay` has patterns too. `format` and `parse` take the tokens `HH` (00 to 23), `H` (0 to 23), `hh` (01 to 12), `h` (1 to 12), `mm`, `ss` and `A` (the AM or PM name from `DateNames::amPm`). Midnight is 12 AM and noon 12 PM. `parse` follows `Date::parse`'s rules: the longest token matches first, other characters must appear as they are, text left over or a field given twice is refused, and `A` ignores ASCII case. A 12-hour `hh` or `h` needs an `A`, and the pattern needs an hour (the minute and second default to 0):

```cpp
wb::TimeOfDay{14, 5}.format("HH:mm");           // "14:05"
wb::TimeOfDay{0, 30}.format("h:mm A");          // "12:30 AM"
wb::TimeOfDay::parse("2:05 pm", "h:mm A");      // 14:05:00
```

`Calendar` (`<widgetbox/calendar.hpp>`) is a month grid that picks one date:

- `setDate` and `date()` hold the selection, which is always a valid date inside the range. `setRange(min, max)` limits it (nullopt for no limit; a min later than the max is swapped, and a selection outside is clamped). `setFirstWeekday` (0 = Monday; without a call the first day of `Context::region()`) and `setVisibleMonth` change the page. None of these emits.
- The header shows the month and year between previous and next month buttons, which turn the page only. Below are the weekday names and always 6 rows of 7 days, so the size never jumps between months.
- The user changes the date with a click on a day (a day of the month before or after turns the page), the arrows (a day, a week), Page Up and Page Down (a month; with Shift, a year) and Home and End (the ends of the week). Each change emits `dateChanged` once. Days outside the range are disabled: a move stops at the end of the range.
- Enter, Space, gamepad A and a click on the selected day emit `dateActivated` (a date picker's "done"); `Widget::activated` follows. Inside a `Dialog` with a default button, Enter clicks that button instead, while Space still emits `dateActivated`. The gamepad D-pad moves focus between widgets, as elsewhere, not the selection.
- In a right-to-left layout a week starts at the right and the previous month button is there too. Left and Right go the way they point, so Left is the next day; the other keys keep their meaning.
- While focused, the selected day draws the focus ring; when the page shows another month, the first selectable day of that month draws it.
- Parts `header`, `weekday`, `day`, `today` and `outside`, each day drawn in its own states: `:checked` for the selection, `:hover`, `:pressed` and `:disabled` (outside the range). The buttons are `CalendarButton`s.
- Screen readers get a `Grid` of `Cell`s, each named with its full date ("Tuesday 22 December 2026") and marked selected or disabled.

```cpp
auto& due = form.add<wb::Calendar>(task.due);
due.setRange(wb::Date::today(), std::nullopt);  // no dates in the past
due.onDateChanged([&](wb::Date d) { task.due = d; });
due.onDateActivated([&](wb::Date) { popup.close(); });
```

### DateField and TimeField

`DateField` (`<widgetbox/date_field.hpp>`) is a text field for a date with a button that opens a `Calendar` in a popup. Its value is `std::optional<wb::Date>`: nullopt while the field is empty.

- `setDate`, `setFormat` (a `Date::format` pattern; without a call `Region::dateFormat`, `"YYYY-MM-DD"` by default) and `setRange(min, max)` emit nothing. A date outside a new range is clamped into it.
- Typing goes through the text field's edit gate, with a filter that keeps the digits, the pattern's other characters and, for a pattern with `MMM` or `MMMM`, the month names' letters.
- Enter or focus leaving the field commits the text: an empty text commits nullopt, text that parses and lies in the range commits that date (rewritten as the format writes it), and `dateChanged` fires when the date changed.
- Text that does not parse, or a date out of range, commits nothing. The field gets `WidgetState::Invalid` (`:invalid`: the built-in themes draw its border in the danger colour), and its accessibility description says why: "Not a date (expected 2026-12-31)" (an example in the field's format), "Before the earliest date 2026-01-01" or "After the latest date 2026-12-31".
- Down, Alt+Down, F4 (ComboBox's keys) or the button opens the calendar on the field's date (else today), with the field's range, and gives it focus; a read-only text field never opens it. The arrows only move the selection there; Enter, Space or a click on a day commits that day and closes the popup. Escape, F4, Alt+Up, Alt+Down or a press outside closes it and commits nothing. Focus goes back to the text field. Screen readers see the text field as expandable, with `Expand` and `Collapse`.
- When the strings or the region change while it shows, the date is written again and stays the same; typed text is kept, and is read in the format it was typed in. The reason for a refused text follows too, unless the app set one.
- In a right-to-left layout the button is at the left, and the date stands at the right of its field but still reads from left to right.
- The DateField itself takes no focus, so `focus()` on it does nothing: call `textField().focus()`.
- `textField()` reaches the `TextField` for a placeholder or a narrower filter (`setInputFilter` can only narrow the date filter).

`TimeField` edits a `std::optional<wb::TimeOfDay>` (nullopt while the field is empty, which is how it starts) in segments: hours, minutes, seconds (`setShowSeconds`) and AM/PM (`setTwelveHour`, which shows 00:30 as "12:30 AM"; its names are `DateNames::amPm` unless `setAmPmNames` gives the field its own).

- Left and Right move to the segment on that side, and a click picks one. The hours are at the left in both layouts; in a right-to-left one the whole time stands at the right of a wider field. Up, Down and the wheel step the current segment, wrapping within it with no carry: minute 59 goes to 0 and the hour stays. On the AM/PM segment they switch the half, as do the first letters of the names ("a", "p").
- Digits type into the current segment: two digits fill it and move to the next one, and a digit no two-digit value can start (a minute's 7) moves on at once. After a pause of `TimeField::kTypePause` seconds, or Left or Right, the next digit starts the segment afresh.
- An empty field shows "--:--" in the `placeholder` part's colour. The first digit or step starts from the range's earliest time, else from 00:00. Delete and Backspace empty the field, unless `setClearable(false)`; `setTime(std::nullopt)` always does.
- `setRange(earliest, latest)` limits the time, both ends included; 22:00 to 06:00 goes over midnight. A time outside a new range is moved to its nearer end. A step stops at the range's end, which may change the later segments too: from 09:30 on, an hour down from 10:00 is 09:30.
- A typed time outside the range shows, but commits nothing: `time()` keeps the last good time. The first of two digits commits at once; when the second gives a time outside the range, `time()` goes back to what it was before the first, and `timeChanged` says so.
- The field gets `WidgetState::Invalid` and the reason ("Before the earliest time 09:00", "After the latest time 17:30" or "Not between 22:00 and 06:00") as soon as nothing still to be typed could bring the time into the range. So "2" for 2:00 PM shows none, since P may follow. Left, Enter, a step and leaving the field show it at once. The entry and the reason stay when the focus leaves.
- While the seconds are hidden the range's seconds still count: a shown minute is accepted when any second of it is, and `time()` takes the nearest one.
- Each user change of `time()` fires `timeChanged` once. `setTime` and the other setters emit nothing.
- The current segment is drawn with the `segment` part's `:focus` rule while the field has focus. Screen readers get one `SpinButton` whose value is the shown time and whose description names the current segment; `Increment` and `Decrement` step it.

```cpp
auto& due = form.add<wb::DateField>(task.due);
due.setFormat("D MMM YYYY");
due.setRange(wb::Date::today(), std::nullopt);
due.onDateChanged([&](std::optional<wb::Date> d) { task.due = d; });

auto& at = form.add<wb::TimeField>(task.time);
at.setTwelveHour(true);
at.setRange(wb::TimeOfDay{9, 0}, wb::TimeOfDay{17, 30});
at.onTimeChanged([&](std::optional<wb::TimeOfDay> t) { task.time = t; });
```

The `widgetbox_editor_shell` example's inspector edits an optional date (Shown from) with a DateField in a custom property-grid editor: an empty field is no date.

### Tooltips

`setTooltip("text")` gives any widget a plain tooltip: it shows after a mouse or pen rests on the widget (or a descendant without a tooltip of its own) for `Window::kTooltipDelay` (0.5 s), below the widget, centred, wrapped at `Window::kTooltipMaxWidth` (320). Two more kinds go in the same popup:

- **Rich text.** `setTooltip(wb::RichText::parse("[b]Ctrl+S[/b] saves"))` shows the markup in a wrapped Label tagged `tooltip-text` (the built-in themes give it the tooltip's 12-unit text and colour). A plain text and a rich text replace each other, and an empty `RichText` clears the tooltip. `tooltip()` then returns the rich text's `plainText()`, which screen readers read as the widget's description and as the tooltip's name. `richTooltip()` returns the rich text, or null.
- **Any widget.** `setTooltipContent(factory)` calls the factory each time the tooltip opens and shows the widget it returns, at most 320 wide inside the tooltip's padding. The widget is hidden when the tooltip hides and destroyed at the next update, so build it fresh from current data. It takes no input: clicks pass through it, as through every tooltip, and nothing in it takes focus. A factory that returns null shows no tooltip; one that throws shows none and the error comes out of the next `Context::update()`. An empty function clears it, and setting a new one hides a tooltip showing the old one. Content and a text may both be set: the content shows, and the text stays what screen readers read. A content-only tooltip gives screen readers nothing of its own to read for the widget, so set a short text as well. `setTooltipContent` returns the widget's own type in chains, as `setTooltip` does.

On one widget a `tooltipAt` spot wins, then the content, then the rich text, then the plain text. The nearest widget with any kind of tooltip wins over its ancestors.

**Disabled widgets.** A mouse or pen that rests on a disabled widget shows its tooltip (or that of the nearest ancestor with one) just the same, so the tooltip can say why the widget is disabled. The widget gets nothing else of a hover: no highlight, no `hoverChanged`, no cursor. A tooltip that waits or shows stays when the widget is enabled or disabled under the pointer.

**During a drag.** While anything is dragged or carried (`Context::dragActive()`: a press-drag, a sticky drag or one from the OS), no hover or focus tooltip opens and one that shows hides. `showTooltip` still works. When the drag ends, the widget under the mouse or pen shows its tooltip after the usual delay, also when the mouse doesn't move, or the focused widget's tooltip comes back (see below). If both have one, the focused widget's shows when a key, a gamepad or the app ended the drag, and the mouse's waits until the mouse moves. The mouse's shows when a mouse press or release ended it.

**Programmatic tooltips.** `Window::showTooltip(anchor)` shows the anchor's own tooltip at once, with no hover and no delay. `showTooltip(anchor, "text")` shows a given text whatever the anchor has. Both use the hover placement and maximum width, and replace any tooltip that is showing or waiting. The tooltip stays until one of these happens:

- the app calls `Window::hideTooltip()`, which runs no user code and is safe anywhere;
- a hover opens another tooltip, which replaces it after the usual delay (moving the pointer, pressing, scrolling and typing leave it);
- a modal (`pushModal`, such as a Dialog) opens and the anchor is outside it, which hides it;
- the anchor is destroyed, hidden or moved to another window, which hides it.

Disabling the anchor leaves it, and `showTooltip` works on a disabled anchor, so a disabled Submit button can say "Sending…". While a modal is up, `showTooltip` refuses anchors outside it. Changing the anchor's own tooltip (its text, rich text or content factory) rebuilds a tooltip that shows it in place, whatever opened it (a hover, focus or `showTooltip`), so a "Volume 40%" readout updated live during a drag stays up; clearing it hides the tooltip. A tooltip showing a given text keeps it. Touch never opens a hover tooltip, but `showTooltip` works on touch-only devices too, since the app calls it, for example from a long press or a help button.

```cpp
save.setTooltip(wb::RichText::parse("Save the file [prompt=Ctrl+S]"));
chart.setTooltipContent([&] {
    auto card = std::make_unique<wb::Column>();
    card->add<wb::Label>(series.name());
    card->add<wb::Label>(std::to_string(series.total()) + " total");
    return card;
});
helpButton.onClick([&] { win.showTooltip(field, "Up to 32 letters and digits"); });
```

**Tooltips on keyboard and gamepad focus.** `Window::setTooltipOnFocus(true)` shows the focused widget's tooltip when focus moves by the keyboard or a gamepad (Tab, the arrows, the D-pad, so that `Window::focusVisible()` is true). It shows after the usual delay, below the widget, with the hover tooltip's precedence (content, then rich, then plain, of the widget or its nearest ancestor that has one). It hides on a focus change, a pointer press, the focus ring turning off, or a pointer move that starts a hover tooltip; other keys leave it. It never shows for pointer focus, nor while something is dragged. When an item carried with a sticky drag is dropped or the drag is cancelled, the focused widget's tooltip starts again with the usual delay, as if the focus had just arrived, unless the mouse ended the drag over a widget with a tooltip. One tooltip shows per window and the latest cause wins: keyboard focus cancels a waiting hover tooltip and replaces a shown one, and the pointer moving onto another tooltip replaces the focus tooltip. It's off by default.

```cpp
win.setTooltipOnFocus(true);  // the keyboard and the pad see the same cards as the mouse
```

**Refreshing the shown tooltip.** A new text or factory on the anchor rebuilds the shown tooltip by itself. When the factory stays the same but what it would build went out of date (the item in an inventory slot changed while its card shows), `Window::refreshTooltip()` rebuilds the tooltip that shows now, in place. It keeps the anchor, the cause (hover, keyboard or gamepad focus, or `showTooltip` with its text, spot and side), the placement and every hide rule; the content factory runs again, and a factory that now returns null hides it. `Window::tooltipAnchor()` is the anchor of the tooltip shown now, or null.

```cpp
inventory.changed.connect([&] { win.refreshTooltip(); });  // the open card shows the new item
```

**A tooltip at a spot.** `Window::showTooltip(anchor, spot, side)` shows the anchor's own tooltip at a rect inside it, such as a chart's data point, instead of below the whole widget. The rect is in the anchor's own frame, like a `TooltipSpot`'s rect. `side` is `TooltipSide::Below` (the default) or `TooltipSide::Above`, and the tooltip flips to the other side when that side has more room. The programmatic rules above all apply. Calling it again for the same anchor moves the tooltip to the new spot and side without rebuilding it, so it doesn't flicker and a content factory runs only once. To change what the card says, update the widgets the factory made:

```cpp
chart.setTooltipContent([&] { return makePointCard(); });  // runs once per show
win.showTooltip(chart, chart.pointRect(i), wb::TooltipSide::Above);
// Later, when the data moves: the same card, moved.
win.showTooltip(chart, chart.pointRect(i), wb::TooltipSide::Above);
```

The `widgetbox_inventory` example's item card is each slot's tooltip content. The window shows it on a hover, and on keyboard and gamepad focus through `setTooltipOnFocus(true)`, so the example keeps no tooltip bookkeeping of its own; an inventory change calls `refreshTooltip()`, so an open card shows the new item. The `widgetbox_dashboard` example's `--tooltip` card is the traffic chart's tooltip content, pinned above a data point with `showTooltip(chart, spot, TooltipSide::Above)` and moved there again every frame.

### Text input rules

A `TextField` or `TextEdit` can refuse an edit before it lands: a refused edit changes nothing (not the text, the caret, the selection or the undo history) and fires `rejected`. Apps no longer need to rewrite the text in `changed`, which moved the caret and filled the undo history.

Each edit that inserts text passes three checks, in this order:

1. **The filter.** `setInputFilter(std::function<bool(char32_t)>)` sees each code point the edit would insert and keeps it when it returns true. A typed character that fails is not inserted. A paste keeps the characters that pass, and `rejected` fires once. An edit left with nothing to insert changes nothing, so a refused character never deletes the selection it would have replaced. `<widgetbox/input_filter.hpp>` has ready-made filters:
   - `InputFilter::digits()`: ASCII 0-9;
   - `InputFilter::decimal()`: ASCII digits, `.`, `,` and `-` (characters only);
   - `InputFilter::alphanumeric()`: ASCII letters and digits;
   - `InputFilter::hex()`: 0-9, a-f and A-F;
   - `InputFilter::noWhitespace()`: everything but Unicode white space.
2. **The max length.** `setMaxLength(n)` counts user-perceived characters (grapheme clusters, the caret's stops); 0, the default, means no limit. Typing at the limit does nothing. A paste or IME commit that would pass it is cut at the last character boundary that fits, never inside an emoji sequence or before a combining mark, and `rejected` fires. A composition's preedit is shown but not counted until it is committed. Existing text is never deleted to make room.
3. **The validator.** `setValidator(std::function<bool(std::string_view)>)` sees the whole text the edit would leave, after the filter and the max length. When it returns false the edit is not applied and `rejected` fires. `InputFilter::decimalValidator()` is the partner of `decimal()`: an optional leading `-`, then digits with at most one `.` or `,`. It accepts the partial texts typing passes through (`""`, `"-"`, `"1."`, `".5"`).

```cpp
auto& price = form.add<wb::TextField>();
price.setInputFilter(wb::InputFilter::decimal()).setValidator(wb::InputFilter::decimalValidator());

auto& level = form.add<wb::TextField>();  // 0 to 255
level.setInputFilter(wb::InputFilter::digits()).setMaxLength(3);
level.setValidator([](std::string_view t) { return t.empty() || std::stoi(std::string(t)) <= 255; });
level.rejected.connect([&] { shake(level); });

auto& code = form.add<wb::TextField>();
code.setInputFilter(wb::InputFilter::hex()).setMaxLength(6);
```

What the checks never see:

- **Deletions.** Backspace, Delete and cut are never refused, so a user can always shorten the text, even below what a validator would accept.
- **Code.** `setText` (and for `TextEdit`, `setText`, `appendText`, document edits, and `insertText` or `applyEdits` called outside an input event) is never checked: the app stays in control. A field already past its max length refuses every insertion until it is short enough.
- **Undo and redo.** They replay edits that were accepted and are never checked again. Undo right after a refused edit undoes the edit before it.

On a `TextEdit` the rules cover every input edit: typing, IME commits, paste, Enter and Tab, the find bar's Replace and Replace All, the input plug-ins and autocomplete. The max length counts the whole document (a line break is one character), and the validator gets the whole document's text, so both cost more on big documents: they are meant for chat boxes and notes. The filter also sees the line breaks and tabs that Enter and Tab insert: with `InputFilter::digits()`, Enter and Tab are refused. An edit at several selections is atomic: if one selection's part fails, or the total would pass the max length, the whole edit is refused, never trimmed. Structured edits, which come through `applyEdits` inside an input event (the plug-ins' line moves, duplicates, comment toggles, auto-indent and auto-close, a formatter, completion inserts and snippets), are atomic too: they bypass the character filter (they re-insert or rearrange text) and are never trimmed. They are refused whole, with `rejected` and no change (their selections are not applied), when the result passes the max length and has more characters than before (one that does not grow the text always passes), or when the validator refuses the result.

A trimmed edit (part of a paste or commit kept) applies, emits `changed` (TextEdit: `edited`), then `rejected`. Text dropped into a field goes through the same checks (next section).

Text that passes the checks but still cannot be used (a date that does not exist, a name already taken) is marked rather than refused: `setInvalidReason("Not a date (expected 2026-12-31)")` (a `Widget` member, so any widget can be marked) gives the field `WidgetState::Invalid` (`:invalid` in theme files; the built-in themes draw the border in the danger colour) and makes the reason its accessibility description. An empty reason clears it. Nothing clears it by itself: the code that checks the text clears it when the text is fixed, as `DateField` does on its next commit. The input dialogs and the property grid's validators mark their fields this way.

### Text drag and drop

`TextField` and `TextEdit` drag and drop text through the session in `<widgetbox/drag_drop.hpp>`, with no code in the app:

- **Dragging out.** A mouse or pen press inside the selection that moves past `kDragThreshold` drags the selected text (`kTextFormat`). A press that does not move places the caret where it went down, as a click always did. Touch never starts a text drag: a finger keeps its taps, holds and selection handles. A password field never drags. A read-only field drags a copy only. In a `TextEdit` with several selections, only the primary one is dragged.
- **Dropping in.** A field takes plain-text drags: text from another application (the OS drop events run the same session), and in-app drags whose data holds `kTextFormat` and nothing else, as text fields' and editors' own drags and an app's plain-text drags do. A drag with formats of its own, such as an item view's rows (`kItemsFormat`) or an app's assets, is left to the widgets around the field, as before. While the drag is over it, a caret shows where the text would land (`dropCaret()`); the selection stays until the drop. The drop goes through the edit gate above as one undo step: a filter or max length trims it, and a refused drop changes nothing and fires `rejected`, as typing does. Then the field takes focus with one caret after the dropped text. Read-only and disabled fields refuse drops.
- **Move or copy.** Within one widget the drop moves the text, or copies it with Ctrl (Option with Apple keys). A drop on the dragged selection, or at its edges, does nothing, and a move must pass the gate untrimmed, so it never loses text. Between widgets the drop copies, unless the source allows only a move. When a field's drag ends in a move to another widget (an app target that answers Move), the field deletes the dragged text as one undo step of its own.

`setDropEnabled(false)` turns a field's drops off (it still drags out). A `DropHandler` set on the field with `setDropHandler` is authoritative: it alone answers, and the built-in text drop never runs. In a `PropertyGrid`, a row with `meta.acceptDrop` turns off its editor's text drops, so drags over the editor stay the row's.

### Read-only TextField

`TextField::setReadOnly(true)` works like `TextEdit::setReadOnly`. The field keeps focus, selection, Select All, copy and scrolling. Typing, IME, Backspace, Delete, cut, paste, undo, redo and the accessibility SetText do nothing, and their keys bubble. It does not take text input, so a phone shows no keyboard; turning it on while the field is focused stops text input and ends a composition. The touch edit bar offers Copy and Select All only. `setText` still applies, so a read-only field is the way to show a value the user may select and copy:

```cpp
auto& id = form.add<wb::TextField>(sessionId);
id.setReadOnly(true);
```

`NumberField` and `ComboBox` are TextFields, and read-only covers their own paths too:

- **NumberField:** no user path changes the value. The field's own drag and a `DragLabel`'s do not scrub (the label shows an arrow cursor, the field an I-beam), `beginScrub` from code does nothing, Up, Down, PageUp and PageDown are not used, and the accessibility Increment and Decrement are not offered. The wheel never changed the value. A press focuses the field, so selecting and copying work. An entry typed before the field became read-only is dropped at its commit. `setValue` still applies.
- **ComboBox:** the list never opens: not from the arrow, Down, Alt+Down, F4, the accessibility Expand or `open()`. A list already open when the field became read-only chooses nothing. An entry typed before is reverted at its commit, with no `committed`. `setText` and `setCurrentIndex` still apply.

The widget gets `WidgetState::ReadOnly`, the `:readonly` state in theme files. The built-in themes fill a read-only `TextField`, `NumberField` or `ComboBox` with the surface colour ([theming guide](theming.md), section 2). Enter on a read-only field still emits `submitted`, since it edits nothing.

### The edit menu and its commands

A right-click in a `TextField` opens an edit menu: Undo, Redo, Cut, Copy, Paste and Select All, each enabled when it would do something. `NumberField`, `ComboBox`, a `DateField`'s text and the library's own fields have it too.

- The click focuses the field and puts the caret there, or keeps the selection when it is inside it. The Menu key and Shift+F10 open the menu at the caret. A touch hold selects text instead; More on the touch edit bar opens the menu.
- A read-only field's menu has only Copy and Select All. A password can't be cut or copied.
- The field counts as still being edited while its menu is open, so a `NumberField` or a `ComboBox` commits nothing until the focus goes elsewhere.
- `contextMenuOpening` is emitted each time the menu opens, after it was filled, so the app can add items, or clear it.
- `setEditMenu(false)` turns the menu off. A right-click then opens the menu of a widget around the field, if one has any. A menu that you set on the field itself with `setContextMenu` opens in place of the edit menu.

`undo()`, `redo()`, `cut()`, `copy()` and `paste()` do the same from code, also while the field doesn't have the focus. A paste goes through the text input rules above. `canUndo()` and `canRedo()` say whether there is a step.

```cpp
word.onContextMenuOpening([&](wb::Menu& menu) {  // word is a TextField
    menu.addSeparator();
    menu.addAction("Look Up", [&] { lookUp(std::string(word.selectedText())); });
});
undoButton.onClick([&] { word.undo(); });
```

`TextEdit` has a menu of its own, with Find... as well ([TextEdit guide](text-edit.md), section 13).

### An Edit menu for the whole app

`Window::performEdit(action)` runs an `EditAction` (Undo, Redo, Cut, Copy, Paste or SelectAll) on the text the user is at, and `Window::canPerformEdit(action)` says whether it would do something. That is the text widget with the focus, or the one that gets it back when the open menu closes. So an Edit menu is one command for each action:

```cpp
wb::Command& copy = ctx.commands().add("edit.copy", "&Copy", wb::Shortcut::parse("Primary+C"));
copy.setUpdater([&ctx](wb::Command& c) {
    const wb::Window* w = ctx.commandWindow();
    c.setEnabled(w && w->canPerformEdit(wb::EditAction::Copy));
});
copy.onTriggered([&ctx] {
    if (wb::Window* w = ctx.commandWindow()) w->performEdit(wb::EditAction::Copy);
});
```

- **Which window.** `Context::commandWindow()` is the window of the menu, toolbar, key or pad button that the command is used from. It is null in code that calls `trigger()` or `update()` itself. An app with one window can use that window instead.
- **Ask `canPerformEdit`, not `hasFocus()`.** An open menu has the focus itself, and it asks its commands again then: an updater runs two or three times for each opening. One that asks a field's `hasFocus()` turns its item off.
- **Shortcuts.** The focused field handles Ctrl+C and the others itself, before any command, so nothing happens twice: the command's shortcut shows in the menu. A key the field leaves alone (Ctrl+Y in a `TextField`) reaches the command.
- **Toolbar buttons.** A click on a button takes the focus from the field. Give the buttons of edit commands `setFocusable(false)`. A button that is shown doesn't ask its command's updater by itself: it stays as the command last was, so a Copy button that is off when the app starts stays off. Ask for it yourself with `Command::update()` in every frame, as `widgetbox_editor_shell` does for Undo and Redo. `commandWindow()` is null there, so the updater then falls back to a window of yours:

  ```cpp
  copy.setUpdater([&ctx, &win](wb::Command& c) {  // win is the app's main window
      const wb::Window* w = ctx.commandWindow();
      c.setEnabled((w ? w : &win)->canPerformEdit(wb::EditAction::Copy));
  });
  app.setUpdateHandler([&copy](double) { copy.update(); });  // app is the wb::App
  ```

- **Half-typed entries.** A `NumberField`, `ComboBox` or `DateField` commits its text when your menu takes the focus, as it does on any lost focus. The action is then for the text it shows after that.
- **An undo of your own.** With nothing to undo in the focused field, `performEdit(EditAction::Undo)` returns false and undoes nothing around it. The app can then run its own undo, as `widgetbox_editor_shell` does.
- **Lists.** A list, table, tree or grid in `SelectionMode::Multi` takes SelectAll.
- **Your own text widget** overrides `Widget::performEditAction` and `canPerformEditAction`. It also returns true from `acceptsTextInput()`, or describes itself with the role `TextField` or `TextEdit`. The search for the text stops at such a widget. At any other, an action that it can't do (Undo in a read-only text) goes on to what is around it.

### A finished edit

`changed` fires with every letter. `TextField::committed` fires once the user has finished, which is the time to save a setting or to make an undo entry:

```cpp
auto& title = form.add<wb::TextField>(document.title());
title.onCommit([&](const std::string& text) { document.setTitle(text); });
```

- It fires on Enter, before `submitted`, or once the focus has left the field. The text must differ from the one at the last commit or `setText`, so an edit that the user took back commits nothing, and Enter and then Tab commit once.
- An open edit menu doesn't count as leaving the field.
- After `setText`, a later commit compares with that text. In a handler of the field's own `changed` or `rejected` it is different: there `setText` is part of the user's edit, so a handler that tidies what is typed still gets its commit, with the tidied text. (In `rejected` that holds while the field has an edit that isn't committed yet.)
- `paste()` and the other edit commands commit too when the field doesn't have the focus, and so does a text that a screen reader sets.
- A handler may remove the field. `submitted` then doesn't follow.
- A `NumberField` emits it for typed entries only, after `editEnded`. Use `editEnded` to hear of every change. In a `DateField` use `dateChanged`: the `committed` of its text field has the text as typed, which may be no date. A `ComboBox` has a few rules of its own (section 3).

### Keyboard kinds and Enter

On a phone the keyboard follows the focused field's hints. Password wins over all of them.

- `setInputKind(TextInputKind)`: Text (the default), Number, Password, Email, Url, Phone, Search or Name. `setInputKind(Password)` is `setPassword(true)`, and the earlier kind comes back when password mode is turned off. A `NumberField` takes the same hints; until `setInputKind` picks a kind it asks for Number (Text when values may be negative), and its autocorrect starts off.
- `setCapitalization(Capitalization)`: Default (the kind decides), Off, Sentences, Words or Characters.
- `setAutocorrect(bool)`.
- `setReturnAction(ReturnAction)`, what Enter does after `submitted` fires:
  - `Submit` (the default): nothing more.
  - `Next`: focus moves to the next widget in Tab order, wrapping as Tab does. On a phone the keyboard stays up.
  - `Done`: the field gives up focus, so a phone keyboard closes.

  The action applies only if the field is still alive and focused after the `submitted` handlers, so a handler that moves focus itself wins.
- `setReturnKey(std::optional<ReturnKey>)`: the label of the Return key (Default, Done, Go, Next, Search or Send). By default it follows the action: Next shows Next, Done shows Done, Submit the default. **The SDL3 backend ignores the label on every platform**, because SDL3 has no way to set it; the keyboard shows its default label. `ReturnAction` works everywhere. A backend that can set the label gets it in `TextInputOptions::returnKey`.

```cpp
auto& email = form.add<wb::TextField>();
email.setInputKind(wb::TextInputKind::Email).setReturnAction(wb::ReturnAction::Next);

auto& chat = hud.add<wb::TextField>();
chat.setMaxLength(120).setReturnKey(wb::ReturnKey::Send).setReturnAction(wb::ReturnAction::Done);
```

A `TextEdit` has `setInputKind`, `setCapitalization`, `setAutocorrect` and `setReturnKey` too. It has no password mode, so the kind `Password` is ignored, and no return action: `setEnterSubmits(true)` makes Enter send ([TextEdit guide](text-edit.md), section 3).

How each kind reaches Android through SDL is in [WidgetBox on phones](mobile.md) (Keyboard kinds on Android).

### Column ids and saved table layouts

Users move, resize, hide and sort a `TableView`'s columns, so an index doesn't name a column for
long. Give each column a `TableColumn::id`, unique within the table, and look its index up when
you need it:

```cpp
table.setColumns({
    {.title = "Name", .sizing = wb::ColumnSizing::Stretch, .id = "name"},
    {.title = "Size", .width = 90, .id = "size"},
});
if (auto i = table.columnIndex("size")) table.setColumnVisible(*i, false);
```

`layoutState()` returns the columns' order, widths, sizing and visibility and the sort as a plain
`TableLayoutState`. Store it as you like and give it to `restoreLayoutState` in the next run:

- A layout from another version of the app is fine: ids the table no longer has are ignored, and
  new columns come after the ones the layout names. A layout can't hide every column.
- Columns without an id are not saved. A restore puts them after the named ones.
- Store `TableColumnState::sizing` too. It tells a `Stretch` or `FitContent` column the user
  resized (now `Fixed`) from one left alone; without it, a restored column keeps the sizing your
  code gave it and the user's width doesn't show.
- `columnMoved`, `columnResized` and `sortChanged` follow for what changed, once everything is
  restored.

`setColumns` also uses the ids: the table stays sorted when the sorted column's id is among the
new columns. Without ids it drops the sort.

### Moving rows

`StringListModel::move(first, count, to)` moves a block of rows. `to` is where the first of them
ends, counted after the block left its old place, as in `TreeStore::move`:

```cpp
names->move(1, 2, 5);  // A B C D E F G H -> A D E F G B C H
```

A drop usually moves several rows, not always neighbours. `StringListModel::moveRows` and
`TreeStore::moveItems` take the dragged keys and the drop's index as they are:

```cpp
list.onDropped([names](const wb::DragEvent& e, const wb::DropPosition& at, wb::DropAction) {
    if (const auto* d = e.data.value<wb::DraggedItems>(wb::kItemsFormat)) names->moveRows(d->keys, at.index);
});
tree.onDropped([store](const wb::DragEvent& e, const wb::DropPosition& at, wb::DropAction) {
    const auto* d = e.data.value<wb::DraggedItems>(wb::kItemsFormat);
    if (d && at.kind == wb::DropPosition::Kind::Between) store->moveItems(d->keys, at.parent, at.index);
});
```

- The rows end up together there, in list or tree order. The index is counted before anything
  moves, unlike `move`'s.
- An item inside another moved item goes with it. `moveItems` returns false, and moves nothing, for
  a target inside one of the items.
- The cost grows with the number of separate blocks: each is a move of its own, after which every
  view of the model updates, and a sorted table sorts again. A few blocks cost little. In a
  list of 100 000 rows, thousands of scattered ones can take seconds, and in a sorted table a
  hundred already do. There, rearrange the data yourself and emit one `reset`. The views then lose
  their selection.
- Each step emits its own `rowsMoved` or `childMoved`. If a handler inserts, removes or moves rows
  in between, `moveRows` stops there, as the rows left may be others by then. `moveItems` goes on,
  as its keys still name the same items.

A model of your own moves its rows, then emits `rowsMoved(first, count, to)` once. `ListView`,
`GridView` and `TableView`, sorted or not, then keep the selection, the current row, a pending
`scrollToIndex` and a running drag on the same data. In a list the key is the row index, so
`selectionChanged` and `currentChanged` follow when a selected or current row changed place.

A row widget that holds the focus, such as a `TextField` a delegate made, stays with its row
through a move, a table sort and a tree move. What was typed stays while the field has the focus.
Once the focus leaves, the row shows the model's text again, so commit the text in the field's
`blurred` handler (or on Enter) if you want to keep it. When the row leaves the view (it was
removed, or moved under a collapsed parent) the view takes the focus. It also does when an
`expanding` handler moves a tree row to another place under the same parent while the tree is
reading that parent's children.

Code that mirrors a `ListModel` by its signals must handle `rowsMoved` too: `StringListModel`
emits it only from `move` and `moveRows`, but other models may emit it at any time.

### Disabled rows

A row can be out of the user's reach while the others work. `StringListModel` takes its index, `TreeStore` its key:

```cpp
names->setEnabled(3, false);
```

A model of your own answers for its rows:

```cpp
bool enabled(std::size_t row) const override { return !locked(row); }
```

- The row is drawn muted, and screen readers say that it is disabled. The user can't select, activate, edit or drag it, nor drop onto it. The arrow keys, typing, Shift ranges and Select All leave it out. Its tooltip still shows. The view's context menu opens there too, but without selecting the row: its commands are for the rows that were selected before.
- Your code can still select one, and a row that is selected or current when it is disabled stays so. So a command of yours, such as Delete, should ask `itemEnabled(index)` first.
- A disabled tree item still opens and closes, and its children stay enabled.
- When an answer changes, emit `rowsChanged` (a tree: `itemChanged`). The two ready-made models do it themselves.
- Keep `enabled` quick: Select All asks it for every row. Update your data before you emit `rowsRemoved`, because the view may ask from within that signal.
- `setRows` of a `StringListModel` enables every row again.
- A view that you derive from `ItemView` itself overrides `keyEnabled`, and `canEditItem` answers false for a disabled row. The built-in views do both.

### Editing rows and cells in place

`setEditable(true)` lets the user rename a row of a `ListView`, `TreeView` or `GridView`, or edit a
cell of a `TableView`, in a text field over it. F2 edits the current row, Enter commits, Escape cancels, and Tab and Shift+Tab
commit and go on to the next or previous row. A click elsewhere commits too. An app `Command` bound
to F2 wins over the edit. Double-click still activates unless you also call
`setEditOnDoubleClick(true)`.

`StringListModel` and `TreeStore` accept any text. A model of your own decides in two functions:

```cpp
bool canEdit(std::size_t row, std::size_t column) const override { return column == 0 && !locked(row); }

std::optional<std::string> commitEdit(std::size_t row, std::size_t, std::string text) override {
    if (text.empty()) return "Enter a name.";  // refused: the user sees this
    names_[row] = std::move(text);
    rowsChanged.emit(row, 1);
    return std::nullopt;                        // accepted
}
```

When a row shows more than the user may change, `editText` gives the part an edit starts from. It is
optional: without it, or for a cell it answers `std::nullopt` for, that is the text shown.

```cpp
std::string text(std::size_t row, std::size_t) const override { return names_[row] + "  (Button)"; }
std::optional<std::string> editText(std::size_t row, std::size_t) const override { return names_[row]; }
```

After a refusal on Enter or Tab the field stays open, marked invalid, with the message in a tooltip.
If the user has already gone elsewhere, a refusal cancels the edit instead.

`beginEdit(key)` starts an edit from code (a Rename menu item, say), and `editStarted` hands you
the `TextField` to set up:

```cpp
files.setEditable(true);
files.editStarted.connect([](wb::ItemKey, std::size_t, wb::TextField& field) {
    field.setSelection(0, field.text().rfind('.'));  // the name without its extension
});
files.editEnded.connect([](wb::ItemKey key, std::size_t, bool committed) { /* ... */ });
```

- The field stays with its row when rows are inserted, removed, moved or sorted around it. If the
  row itself goes, or the model is reset, the edit is cancelled.
- From `commitEdit`, emit the change you made (`rowsChanged`, `itemChanged`). If you emit `reset`
  instead, Tab goes on to the next item in a tree, whose keys last, but ends in a list or a table.
- Text the user left unchanged ends the edit as cancelled, and `commitEdit` is not called.
- Holding Escape on after it cancelled the edit does nothing more: a popup or dialog around the view
  closes on the next press.
- While `commitEdit` runs, `beginEdit` returns false. Start a follow-up edit from `editEnded`.
- A handler of the model's own `rowsInserted`, `rowsRemoved`, `rowsMoved` or `reset` may run before
  the view has seen the change. There `beginEdit` returns false, and `commitEditor` returns false
  and commits a moment later, into the right row. In the view's `currentChanged` and
  `selectionChanged` both work.
- A context menu over the field keeps the edit open.
- Rows built by an `ItemDelegate` are not edited this way: put a `TextField` in the delegate.

In a table, F2 edits the first visible column of the current row that `canEdit` allows, and a double
click (with `setEditOnDoubleClick(true)`) the cell under the pointer. Tab goes on to the row's next
editable cell, then to the next row. `beginEdit(row, column)` and the table's `editStarted` and
`editEnded` name a column by its display index, hidden columns included, like the table's other
signals. Your model's `canEdit` and `commitEdit` get the `modelColumn`:

```cpp
table.setEditable(true);
if (auto i = table.columnIndex("name")) table.beginEdit(row, *i);
```

- The row is always the model's, sorted or not. When a commit sorts the row elsewhere, Tab goes on in
  the row at its new place; from the row's last editable cell it goes to the row that was next before
  the commit.
- The field stays with its column when columns are moved, resized or restored from a saved layout.
  Hiding the column, or replacing the columns with `setColumns`, cancels the edit.
- A column with a delegate is not edited this way.

A screen reader reads the field as named by the text its row had when the edit started, or in a
table by the column's title (else the row's text). When that is blank the field takes the view's
accessible name, else "Text". To name it yourself, call `setAccessibleName` on the field from
`editStarted`; the name lasts for that edit. A screen reader can also set the text of an editable
row or cell without the field, replacing what the field would start from. On Android and Linux it
cannot where your `editText` differs from the text shown: see [accessibility](accessibility.md).

### Rows of different heights

The rows of a list, tree or table have one height until you give the view a function that answers each row's height, or let it measure them (below). The function answers in layout units. It gets the row's key: the row index in a list, the item's id in a tree, the model row in a table, sorted or not.

```cpp
list.setRowHeights([notes](wb::ItemKey row) { return notes->hasPreview(row) ? 56.f : 24.f; });
```

- **When it runs.** Once per row, after the next layout, and the answers are remembered. It runs again for rows the model reports as changed (`rowsChanged`, `itemChanged`), for new rows, and for all rows after a model `reset`. Removing, moving and sorting rows, and collapsing and expanding a tree item, ask for no row whose height is known. When something else changes the heights, such as a font size or a density setting, call `refreshRowHeights()`.
- **Bad answers.** A height that is not finite, not positive or above 1,000,000 counts as `rowHeight()`.
- **What stays in place.** When rows above the first visible one change, are added or go, the view scrolls by the same amount in the same update, without an animation, so what the user reads does not move. A view scrolled to the top stays at the top. A sort, a model `reset` and clearing and refilling the model keep the scroll offset instead.
- **Keys.** PageDown goes to the last row that fits in the view together with the current one, and at least one row on. PageUp does the same upwards.
- **Keep it simple.** The function should only answer. Every row is asked, not just those on screen, so look a height up rather than measure text in it. If it throws, that row has `rowHeight()` until it changes, and the exception comes out of `Context::update()`.

`setRowHeights({})` makes the rows uniform again. A `GridView` has cells of one size and no such function.

#### Rows measured from their content

When a delegate's content knows its own height, such as a wrapping label, let the view measure it:

```cpp
list.setDelegate({[](wb::ViewItem& item) -> wb::Widget& { return item.add<wb::Label>("").setWrap(true); },
                  [notes](wb::ViewItem& item, wb::Widget& w) {
                      static_cast<wb::Label&>(w).setText(notes->body(item.index()));
                  }});
list.setRowSizing(wb::RowSizing::Measured);
```

- **What is measured.** The delegate's content at the row's inner width, plus the row's padding. A table row takes its tallest delegate cell, each at its column's width. Text cells do not count, so give a column whose text must fit a delegate. A row without delegate content has `rowHeight()`.
- **When.** Once a row is bound, before it shows. The height is remembered until the row's data, its content, the width, the theme, the font or the scale changes. Content that grows later, such as an image that has loaded, resizes its row in the next update.
- **Estimates.** A row that has never been bound counts with `rowHeight()`, so the thumb of the scroll bar changes while the user scrolls to new rows. A `setRowHeight` near the usual height keeps that small. With one far too low, the list races over the last few units of the thumb's way.
- **After a `reset`.** The old heights serve as estimates until the rows show again, so a reset with the same data shows the same rows. With other data the offset is kept, and rows not shown yet count with the old heights at first.
- **What stays in place.** In this order: the row of a `scrollToIndex` that is not finished, the bottom for a view scrolled to the very bottom, and otherwise the first visible row that already showed. A scroll by the user drops a pending `scrollToIndex`, and a scroll up leaves the bottom. Rows appended below do not scroll the view: call `scrollToIndex` with the last row to follow a log or a chat.
- **`setRowHeights`** and measured rows exclude each other: the last one set wins.

## 6. Paths and Windows rules

Core never asks the OS about a path. Every path operation goes through `<widgetbox/path.hpp>` and takes a `PathStyle` (`Posix` or `Windows`). So Windows rules work, and are tested, on every host. `nativePathStyle()` is the compile-time answer for the platform.

The helpers are:

- `normalizePath`, `joinPath` and `parentPath` (the root's parent is the root);
- `fileName` and `fileExtension` (`".png"`, and empty for dot files such as `.profile`);
- `isAbsolutePath` and `pathsEqual`;
- `isPathWithin(root, path, style)`;
- `matchesFilePattern(name, pattern)`, with `*` and `?`, ASCII case-insensitive on every platform.

### Windows rules

Under `PathStyle::Windows`:

- `/` and `\` are both separators, and `\` is written.
- Roots are a drive (`C:\` or `C:`), a UNC share (`\\server\share`, which `..` never climbs above) or a separator.
- Names compare ASCII case-insensitively. This assumes case-insensitive directories; a directory made case-sensitive (as WSL can) is not modelled.
- Each name loses its trailing dots and spaces before it is compared. A name made only of dots and spaces with two or more dots counts as `..`.

`isPathWithin` is meant for confinement, so it refuses too much rather than too little. It answers false:

- when either path holds a NUL byte;
- under Windows rules, when a name past the root is a device name (`CON`, `PRN`, `AUX`, `NUL`, `CONIN$`, `CONOUT$`, `COM0`-`COM9`, `LPT0`-`LPT9`, and COM or LPT with a superscript 1, 2 or 3; in any case and with any extension);
- when a name holds a `:` (an alternate data stream);
- when a name looks like an 8.3 short name (`~` followed by a digit);
- when either path is in the device namespace (`\\.\`, `\\?\`) or the NT namespace (`\??\`);
- when a UNC path lacks its server or share;
- when any name other than the last reads differently trimmed than as written. Win32 trims only the last name, so `C:\Root \x` and `C:\a\...\Root\x` are not inside `C:\Root`.

Symbolic links are not resolved, so confine only a directory you control.

Theme files use the same check for their roots: set `ThemeParseOptions::pathStyle` (default `nativePathStyle()`) to pin the rules.

## 7. Writing a FileSystem

A file dialog browses a `wb::FileSystem`, held by `std::shared_ptr`. The dialog keeps it alive while a listing is pending. Every member is called on the UI thread.

| Member | Contract |
|---|---|
| `pathStyle()` | How paths are written (default `Posix`). |
| `places()` | Labelled locations for the dialog's side list (home, desktop, documents, downloads, then the roots). Default: none. A `PlaceKind` other than `Custom` lets the dialog show the folder's name in the user's language. |
| `stat(path)` | A `FileInfo` (name, kind, size, modified time in Unix seconds when known, hidden), or `nullopt` when nothing is there. |
| `listDirectory(path, done)` | Calls `done(DirectoryListing)` exactly once, on the UI thread, either before it returns or later. A folder that cannot be listed answers `ok = false` with a message, which the dialog shows, and a `FileError` code when it knows the reason: the dialog then shows its own translated text where `Context::strings` has one. |
| `makeDirectory(path)` | Creates the folder and its missing parents. True when it is a folder afterwards. Default: false (New Folder then shows "Cannot create folder"). |
| `formatTime(seconds)` | The Modified column's text. Default: UTC `YYYY-MM-DD HH:MM`. The dialog writes the date of a text in this form as the region does (`Region::dateFormat`), and shows any other text as it is. |
| `showSystemPicker(options, done)` | The hand-off to a system picker, below. Default: false. |

### The listDirectory contract

`done` must run exactly once and on the UI thread. It may run before `listDirectory` returns, or later. For a slow, remote or virtual file system, list on a worker and answer through `Context::post`:

```cpp
void listDirectory(std::string_view path, std::function<void(wb::DirectoryListing)> done) override {
    pool_.run([ctx = ctx_, p = std::string(path), done = std::move(done)]() mutable {
        wb::DirectoryListing listing = readFolder(p);  // on the worker
        ctx->post([done = std::move(done), listing = std::move(listing)]() mutable {
            done(std::move(listing));  // on the UI thread
        });
    });
}
```

The dialog numbers its requests and drops every answer but the newest. It ignores answers that arrive after it closed, because its callbacks hold a weak token and never the dialog itself. So a late `done` is always safe to call.

### MemoryFileSystem and the desktop file system

`wb::MemoryFileSystem` is an in-memory, Posix-style tree. Build it with `addDirectory`, `addFile(path, size, modified)` and `remove`. It also offers:

- `setListError(path, message)` to make a listing fail;
- `setPlaces(...)` to set the side list;
- `setDeferred(&ctx)` to answer listings through `Context::post`.

It suits tests, asset packs and virtual file systems. The editor shell's smoke run uses one, so it never lists the user's folders.

`wb::sdl3::FileSystem` (or the shared `app.fileSystem()`) is the desktop file system.

- It lists with `SDL_EnumerateDirectory` and `SDL_GetPathInfo`, synchronously on the UI thread. A host that wants a worker wraps it.
- Its places are Home, Desktop, Documents and Downloads, then the roots (`/`, or the drives C: to Z: on Windows).
- `formatTime` shows local time.
- On phones `places()` holds only what SDL answers, which is often just `/` (Android reports none of the user folders), and an app generally cannot list `/`. Pass `FileDialogOptions::startDirectory`. On Android and iOS `places()` starts with the app's own storage (`Documents` and `Cache`, see `phonePlaces()` and the [mobile guide](mobile.md), section 19).

### showSystemPicker

`openFileDialog` first calls `fs->showSystemPicker(options, done)`. When that returns true, the host's own picker owns the request and no WidgetBox dialog is drawn. The picker can be Android's Storage Access Framework, the iOS document picker or a native desktop dialog. The host then calls `done` once, on the UI thread. `wb::App` plugs in the Android and iOS pickers (modes, `content://` paths and limits in the [mobile guide](mobile.md), section 19); on the desktop no system picker is used, so the WidgetBox dialog opens, and a host can plug in its own here. WidgetBox-drawn dialogs are meant for desktops.

## 8. File dialogs

```cpp
wb::openFileDialog(win, app.fileSystem(),
                   {.title = "Open Scene",
                    .mode = wb::FileDialogMode::Open,
                    .filters = {{"Scenes", {"*.scene"}}, {"All files", {}}}},
                   [&](const wb::FileDialogResult& r) {
                       if (r.accepted) load(r.paths.front());
                   });
```

**Modes.** `FileDialogMode` picks one of four modes:

- `Open`: one file.
- `OpenMultiple`: several files.
- `Save`: appends `defaultExtension` (or the selected filter's first `*.ext`) to a name without one. When `confirmOverwrite` (default true) is set, it asks before replacing a file.
- `SelectFolder`: a folder.

**Filters.** Filters hide the files that match none of their patterns, and never hide folders. A filter with no patterns shows all files.

**Options.**

- `startDirectory`: the folder to open in. Default: the first place.
- `defaultName`: the name to start with.
- `filterIndex`: the filter selected at first.
- `showHidden`: show hidden entries at first.
- `folderIcon` and `fileIcon`: optional `wb::Icon`s drawn in the Name column. Thumbnail and icon views are out of scope; a host builds an asset browser from `GridView`.

**Results.** `done` runs once, after the dialog closed, and the dialog then removes itself. Its `FileDialogResult` holds:

- `accepted`;
- `paths`: absolute and normalised in the file system's style;
- `filterIndex`;
- `directory`: the folder shown last.

Cancel, Escape and closing the dialog answer `accepted = false`.

**Language.** The dialog's own texts, a new folder's name included, come from `Context::strings` and follow a change while it is open. Your title, filter names and column titles stay as you set them.

**The dialog.** It is a movable, resizable `Dialog` with a default card of 720 x 480 units, wider where the texts of the navigation row need it, and shrunk to 90 % of a smaller window. It holds:

- a navigation row: Back, Forward, Up, an editable path field, Refresh, New Folder (in the Save and SelectFolder modes) and "Show hidden";
- the places list;
- a sortable table (Name, Size, Modified), with folders always first, also when sorted descending;
- the name `ComboBox`, which completes from the listed names;
- the filter drop-down;
- a status line tagged `file-error`.

### The file dialog's keys

| Key | Where | Does |
|---|---|---|
| Enter, a double click or a double tap | a folder's row | enters it |
| Enter, a double click or a double tap | a file's row | accepts it (Open modes); takes its name and saves (Save) |
| Backspace, Alt+Up | the table | goes up (the folder it came from is selected) |
| Alt+Left, Alt+Right | anywhere in the dialog | back, forward (forward, back in a right-to-left layout) |
| letters and digits | the table | type-ahead: jumps to the next row whose name starts with the typed prefix (ItemView's) |
| Enter | the path field | `stat`s the path: a file is accepted (Open and Save modes); a folder, or a path `stat` cannot answer for, is listed, and a listing error such as "No such folder: /nope" shows in the status line while the folder is kept |
| Enter | the name field | accepts, as the default button does (a name that is a folder is entered instead) |
| Tab, Shift+Tab | anywhere | move between the controls (the dialog traps focus) |
| Escape | anywhere | closes an open completion list first, then cancels the dialog |
