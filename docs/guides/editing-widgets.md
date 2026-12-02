# Editing widgets and file dialogs

Layer 2d-1 adds the widgets an inspector and a desktop tool edit values with, each usable on its own:

- `NumberField` and `DragLabel` (`<widgetbox/number_field.hpp>`): Unity-style numeric drag fields.
- `ComboBox` (`<widgetbox/combo_box.hpp>`): an editable drop-down.
- `ColorPicker` and `ColorButton` (`<widgetbox/color_picker.hpp>`), with `ColorF` (`<widgetbox/color.hpp>`).
- Form additions to Layer 1:
  - `TextField::setPassword`;
  - `Checkbox::setIndeterminate` and `ProgressBar::setIndeterminate`;
  - `Slider::setOrientation`;
  - movable and resizable dialogs (`Dialog::setMovable`, `setResizable`).
- File dialogs drawn by WidgetBox (`<widgetbox/file_dialog.hpp>`) over a `FileSystem` adapter (`<widgetbox/file_system.hpp>`), and lexical path helpers (`<widgetbox/path.hpp>`).

All of it lives in `widgetbox::core`. The two exceptions are `wb::sdl3::FileSystem` and `wb::App::fileSystem()`, which call SDL and live in `widgetbox::sdl3`. The `widgetbox_editor_shell` example shows them in its inspector and in File > Open... and Save As.... The property grid that builds inspectors from these widgets, with multi-object editing, arrays, custom editors and undo, is Layer 2d-2: see the [inspector guide](inspector.md).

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

Setters such as `setValue` and `setColor` emit nothing. They never open a session, so code that applies an undo does not record a new one.

## 2. NumberField and DragLabel

A `NumberField` is a `TextField` that shows a number.

Its value is a `double` that is always finite and always inside `[minimum(), maximum()]` (default: unbounded).

- `setInteger(true)` rounds every value and limits the range to plus or minus 2^53.
- `setStep(s)` snaps values to `minimum + k * s` (or to `k * s` when there is no minimum).
- `setDecimals(n)` (default 3, at most 9) sets how many decimals are shown, with trailing zeros trimmed.
- `setPrefix("X")` draws a short label inside the field.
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
- **Up and Down:** step by `step()` (1 without a step). PageUp and PageDown step by ten of those. Each press is a session.
- **The wheel:** not used, so an inspector scrolls.

Numbers are parsed and written without the C locale, by integer arithmetic. A `,` is a decimal point in every locale, so `0,5` is 0.5. `1e400`, `nan` and garbage are refused. Values from 1e15 up are shown as `m.mmmmme+N`. A field never holds NaN or infinity.

## 3. ComboBox

A `ComboBox` is a `TextField` with a drop-down list of items:

```cpp
auto& layer = form.add<wb::ComboBox>(
    std::vector<std::string>{"Default", "Enemy", "Player", "UI", "Water"}, "Default");
layer.setCustomTextAllowed(false);
layer.onItemChosen([](int i) { /* a row was chosen */ })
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
- **Enter on a highlighted row, or a click on a row:** chooses that row. The text becomes the item, the list closes, and the box emits `itemChosen(index)`, then `committed(text)`.
- **Escape:** closes the list. A second Escape bubbles, so a dialog closes.

So "type `pl`, Down, Enter" picks "Player" from the items above.

**Commit rules.**

- Enter with nothing highlighted, Tab-away and blur commit the typed text. `committed` is emitted only when the text changed since the last commit.
- Text set from code (`setText`, `setCurrentIndex`) emits nothing and becomes the new baseline.
- With `setCustomTextAllowed(false)`, committing text that is not an item (exact, case-sensitive) reverts to the last committed text and emits nothing.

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

### ColorButton

A `ColorButton` is a swatch that opens a `ColorPicker` in a popup below it. A translucent colour shows half opaque and half over a checkerboard.

The popup is one session. The first change emits `editBegun`, and every change emits `colorChanged`, so the edit previews live.

- **Commit:** a press outside the popup, the button again, Enter, or `close(true)` commits with `editEnded(true)`.
- **Cancel:** Escape, Back, gamepad B or `close(false)` restore the colour the popup opened with and end with `editEnded(false)`.
- **No change:** closing the popup without a change emits nothing. The picker's own sub-sessions never end the button's session.

**Escape cancels the whole colour edit, uncommitted sub-field text included.** The window closes the topmost dismissible popup before any focused control sees the key (`Popup::dismissByKey`). So Escape while you type in the hex field or a channel field does not just revert that field: it closes the popup and restores the colour from when the popup opened. Escape during a drag in the area or a strip cancels only that drag, because the window cancels pointer gestures first.

`setMixed(true)` draws a diagonal hatch, for several objects with different colours, until a colour is set.

A gamepad can open the popup and pick a swatch, but it cannot move the area's marker. This is open in the [follow-up notes](../superpowers/notes/2026-10-21-layer1a-followups.md) ("From Layer 2d-1").

## 5. Form additions

- **Password fields.** `TextField::setPassword(true)` shows one bullet per character and makes Copy and Cut copy nothing. A double click selects all. `text()` still returns the real text. A platform "secure input" hint, such as a password keyboard or no IME, is Layer 4.
- **Indeterminate Checkbox.** `Checkbox::setIndeterminate(true)` draws the part `mixed`, a dash, for a boolean shared by objects that differ. Activating the box checks it.
- **Indeterminate ProgressBar.** `ProgressBar::setIndeterminate(true)` sweeps a segment across the track. It repaints from a timer that runs only while the bar is shown.
- **Vertical Slider.** `Slider::setOrientation(wb::Orientation::Vertical)` puts the minimum at the bottom. Up and Down step the value.
- **Movable and resizable dialogs.**
  - `Dialog::setMovable(true)` moves the card by its title.
  - `setResizable(true)` resizes the card by its edges and corners, with a grip (part `grip`) at the bottom-right corner.
  - `setCardSize` and `resetPlacement` set the size and the placement from code.
  - Escape during a move or resize restores the card.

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
| `places()` | Labelled locations for the dialog's side list (home, desktop, documents, downloads, then the roots). Default: none. |
| `stat(path)` | A `FileInfo` (name, kind, size, modified time in Unix seconds when known, hidden), or `nullopt` when nothing is there. |
| `listDirectory(path, done)` | Calls `done(DirectoryListing)` exactly once, on the UI thread, either before it returns or later. A folder that cannot be listed answers `ok = false` with a message, which the dialog shows. |
| `makeDirectory(path)` | Creates the folder and its missing parents. True when it is a folder afterwards. Default: false (New Folder then shows "Cannot create folder"). |
| `formatTime(seconds)` | The Modified column's text. Default: UTC `YYYY-MM-DD HH:MM`. |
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

**The dialog.** It is a movable, resizable `Dialog` with a default card of 720 x 480 units, shrunk to 90 % of a smaller window. It holds:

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
| Alt+Left, Alt+Right | anywhere in the dialog | back, forward |
| letters and digits | the table | type-ahead: jumps to the next row whose name starts with the typed prefix (ItemView's) |
| Enter | the path field | `stat`s the path: a file is accepted (Open and Save modes); a folder, or a path `stat` cannot answer for, is listed, and a listing error such as "No such folder: /nope" shows in the status line while the folder is kept |
| Enter | the name field | accepts, as the default button does (a name that is a folder is entered instead) |
| Tab, Shift+Tab | anywhere | move between the controls (the dialog traps focus) |
| Escape | anywhere | closes an open completion list first, then cancels the dialog |
