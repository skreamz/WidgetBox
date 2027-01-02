# WidgetBox

**MADE WITH CLAUDE**

API reference: https://skreamz.github.io/WidgetBox/

WidgetBox is a professional, open-source C++ GUI library that works with any graphics backend and has the same look and feel on every platform. It is a retained-mode widget tree with lambda callbacks, designed for engine editors, in-game UI and standalone cross-platform apps. It draws its own widgets instead of using OS-native controls.

<p align="center">
  <img src="docs/images/game_ui.png" alt="The game UI example: a styled main menu over a 3D arena" width="820">
</p>

<table>
  <tr>
    <td width="50%"><img src="docs/images/theme_switcher.png" alt="The theme switcher: the same widgets in the dark and light themes"><br><sub><b>Themes</b>: dark and light side by side, restyled live from theme files (<code>examples/theme_switcher</code>)</sub></td>
    <td width="50%"><img src="docs/images/effects_gallery.png" alt="The effects gallery: glow, outline, shadow, wobble, shine and backdrop blur"><br><sub><b>Effects</b>: glow, shine, wobble, ripple, custom shaders and backdrop blur (<code>examples/effects_gallery</code>)</sub></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/images/scene_editor.png" alt="The scene editor: one game screen drawn plain and skinned"><br><sub><b>Scene editor</b>: one screen built from widgets, drawn plain and skinned (<code>examples/scene_editor</code>)</sub></td>
    <td width="50%"><img src="docs/images/data_views.png" alt="Data views: a virtualized thumbnail grid of generated assets"><br><sub><b>Data views</b>: virtualized trees, lists, tables and thumbnail grids (<code>examples/data_views</code>)</sub></td>
  </tr>
</table>

Showcase apps, each a small finished product built only from WidgetBox widgets, with invented content:

<table>
  <tr>
    <td width="50%"><img src="docs/images/code_ide.png" alt="A code IDE: a file tree, a code editor with a breakpoint and an error, and a build console"><br><sub><b>Code IDE</b>: docked editors, syntax highlighting, completion, find and a build console (<code>examples/code_ide</code>)</sub></td>
    <td width="50%"><img src="docs/images/dashboard.png" alt="An analytics dashboard: KPI cards, a traffic chart with a tooltip, a donut, goals, a bar chart and a live table"><br><sub><b>Dashboard</b>: live KPI cards, charts painted by the app and a sortable events table (<code>examples/dashboard</code>)</sub></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/images/media_player.png" alt="A music player: an album grid with generated covers, a track list, a now-playing panel and a transport bar"><br><sub><b>Media player</b>: generated covers, simulated playback, and a layout that switches live to a phone-sized one (<code>examples/media_player</code>)</sub></td>
    <td width="50%"><img src="docs/images/inventory.png" alt="An RPG inventory: a character sheet, an equipment figure, a bag of items and a comparison tooltip"><br><sub><b>Inventory</b>: a fully skinned RPG screen with drag and drop, comparison tooltips and gamepad prompts (<code>examples/inventory</code>)</sub></td>
  </tr>
</table>

## Build

```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

Options: `WIDGETBOX_BUILD_TESTS`, `WIDGETBOX_BUILD_EXAMPLES` (both ON when top-level), `WIDGETBOX_BACKEND_SDL3` (ON by default), `WIDGETBOX_SDL3_TARGET`, `WIDGETBOX_BACKEND_VULKAN` (ON by default) and `WIDGETBOX_VULKAN_HEADERS_TARGET` (see Vulkan renderer, below), `WIDGETBOX_TEXT` (ON by default), `WIDGETBOX_USE_SYSTEM_DEPS`, `WIDGETBOX_FREETYPE_TARGET` and `WIDGETBOX_HARFBUZZ_TARGET` (see Text, below), `WIDGETBOX_INSTALL` (ON when top-level; see Installing and find_package, below), and `WIDGETBOX_BUILD_DOCS` (OFF by default; builds the Doxygen API reference as the `widgetbox_docs` target and needs Doxygen 1.10 or newer).

## Quick start

Standalone apps let WidgetBox own the window and the loop. The app redraws only when something changes (input, animation, invalidation), so an idle app uses about 0 % CPU.

```cpp
#include <cstdio>
#include <exception>

#include <widgetbox/app.hpp>
#include <widgetbox/widgets.hpp>

int main() try {
    wb::App app{"My App"};
    auto& root = app.window().root();
    root.add<wb::Button>("Click me").onClick([] { /* ... */ });
    return app.run();
} catch (const std::exception& e) {
    // wb::App throws if SDL cannot open a window or create a GPU device.
    std::fprintf(stderr, "%s\nWithout a usable GPU, try WIDGETBOX_APP_HEADLESS=1.\n", e.what());
    return 1;
}
```

`WIDGETBOX_APP_HEADLESS=1` runs the App and its loop with no GPU renderer (on the desktop no window appears, and no display is needed), which is enough to check that an app starts.

```cmake
target_link_libraries(app PRIVATE widgetbox::sdl3)
```

The runnable examples are built with `WIDGETBOX_BUILD_EXAMPLES`; among them are `build/examples/widgetbox_hello_world` (a card, a counter, a second window), `build/examples/widgetbox_theme_switcher` (dark and light themes, UI zoom and a scoped theme), `build/examples/widgetbox_editor_shell` (the editor chrome: a menu bar, a context menu, a toolbar, splitters, a confirmation dialog, toasts and undo, at the editor density, with docking, the property grid and TextEdits) and `build/examples/widgetbox_embedded` (a host that owns its window, device and loop and embeds WidgetBox with the borrowing renderer). `widgetbox_game_ui` (the game UI example) is mobile-ready like `widgetbox_hello_world` (icons, Android and iOS packages); `widgetbox_editor_shell` has an icon and is desktop-only (`DESKTOP_ONLY`), as is `widgetbox_scene_editor` (a WYSIWYG editor for game screens, with its own paragraph below). Each has a smoke test (`ctest -R example_`): those of the hello world, the theme switcher and the editor shell are headless, and the embedded one draws real frames on a GPU device (label `gpu`, skipped without one).

## Widgets

WidgetBox has Label, Button, Checkbox, Radio, Switch, Slider, ProgressBar, TextField, Dropdown, ScrollArea, Image, Panel (`panel.setTag("frame")` makes it a frame: a border and no fill), WrapRow (a row that goes on in a new line when it is full, for tags and chips), Spacer and Separator, and tooltips on any widget through `Widget::setTooltip` (not a widget of their own: the window shows them in its overlay). `<widgetbox/widgetbox.hpp>` includes them all. Every widget is themeable per type, tag, part and state (see `wb::Theme`). The interactive ones take the mouse, touch, pen and keyboard, and gamepad focus navigation reaches them.

**Checkbox** (and **Radio**, whose siblings under one parent form a group):

```cpp
auto& box = root.add<wb::Checkbox>("Show grid", true);
box.onToggle([](bool on) { std::printf("grid %s\n", on ? "on" : "off"); });
box.setChecked(false);  // emits nothing
```

`setWrap(true)` lets a long text of a Checkbox, Radio or Switch take several lines.

**Slider** (min, max, value; arrow keys and the D-pad step it):

```cpp
auto& volume = root.add<wb::Slider>(0.0f, 100.0f, 50.0f);
volume.setStep(5);
volume.onChange([](float v) { std::printf("volume %.0f\n", static_cast<double>(v)); });
```

`editBegun` and `editEnded` mark one whole drag or key step, and Escape during a drag puts the old value back. `setValueText` gives screen readers words for the value.

**TextField** (single line, with selection, clipboard, undo and inline IME composition; on a phone, focusing it shows the on-screen keyboard):

```cpp
auto& name = root.add<wb::TextField>();
name.setPlaceholder("Your name");
name.onChange([](const std::string& s) { /* every edit */ }).onSubmit([](const std::string& s) { /* Enter */ });
name.onCommit([](const std::string& s) { /* a finished edit: Enter, or the focus left */ });
```

Text input rules (`TextField` and `TextEdit`) refuse an edit before it lands, so the caret, the selection and the undo history stay as they were. There is no need to fix the text up in `changed`. Each edit passes the filter, then the max length, then the validator:

- `setInputFilter(f)` keeps the inserted code points `f` accepts. The ready-made filters are `wb::InputFilter::digits()`, `decimal()`, `alphanumeric()`, `hex()` and `noWhitespace()`.
- `setMaxLength(n)` counts user-perceived characters (grapheme clusters); 0 means no limit. Typing at the limit does nothing, and a longer paste or IME commit is cut at a character boundary.
- `setValidator(v)` sees the whole text the edit would make and refuses the edit when `v` returns false. `InputFilter::decimalValidator()` pairs with `decimal()`: one separator and a leading minus.
- `rejected` fires when an edit is refused or cut.

A TextEdit's filter also sees the line breaks and tabs that Enter and Tab type. Structured edits (plug-in and formatter edits through `applyEdits`: line moves, auto-indent, completions) bypass the filter and are never trimmed: they are refused whole when they would grow the text past the max length or the validator refuses the result.

Deletions (Backspace, Delete, cut), `setText` from code, and undo and redo are never checked. `setReadOnly(true)` keeps selecting and copying but refuses every edit, shows no on-screen keyboard and gives the theme the `:readonly` state. On a phone, a TextField's `setInputKind` (Email, Url, Phone, Search, Name, ...), `setCapitalization` and `setAutocorrect` pick the keyboard; a TextEdit has them too, and `setEnterSubmits(true)` makes its Enter send. `setReturnAction` says what Enter does after `submitted`: `Submit` (nothing more), `Next` (focus moves on, as Tab does) or `Done` (the field gives up focus and the keyboard closes). `setReturnKey` labels the Return key, but the SDL3 backend ignores the label on every platform; `ReturnAction` works everywhere. See the [editing widgets guide, section 5](docs/guides/editing-widgets.md#text-input-rules).

```cpp
auto& price = form.add<wb::TextField>();
price.setInputFilter(wb::InputFilter::decimal()).setValidator(wb::InputFilter::decimalValidator());
price.setReturnAction(wb::ReturnAction::Next);  // Enter moves on to the next field

auto& port = form.add<wb::TextField>();  // a whole number up to 65535
port.setInputFilter(wb::InputFilter::digits()).setMaxLength(5);
port.setValidator([](std::string_view t) { return t.empty() || std::stoul(std::string(t)) <= 65535; });
port.rejected.connect([] { /* a shake or a sound */ });

auto& chat = hud.add<wb::TextField>();
chat.setMaxLength(120).setReturnKey(wb::ReturnKey::Send).setReturnAction(wb::ReturnAction::Done);
```

**Dropdown** (select-only; the list opens in a popup):

```cpp
auto& size = root.add<wb::Dropdown>(std::vector<std::string>{"Small", "Medium", "Large"});
size.setSelected(1);
size.onChange([&](std::size_t i) { std::printf("%s\n", size.items()[i].c_str()); });
```

Typing letters goes to the matching entry, also while the list is closed. `setItemEnabled(i, false)` keeps one entry out of the user's reach.

**ScrollArea** (a vertical column by default; the wheel, touch drags (with a kinetic fling when released fast), the scrollbars and PageUp/PageDown scroll it, and keyboard focus scrolls into view; one with nothing focusable inside becomes a Tab stop whose arrow keys scroll it, see Virtualized views below):

```cpp
auto& list = root.add<wb::ScrollArea>();
list.layout().stretch = 1;
for (int i = 0; i < 100; ++i) list.add<wb::Label>("Row " + std::to_string(i));
```

By default, scrolling moves the placed children (`Widget::translateChildren`) instead of laying them out again: their `bounds()` shift by the offset change, and no `measure` or `arrange` runs. An open popup anchored inside makes the area lay out instead, and a subclass whose `translatesOnScroll()` is false places its content again.

### Everyday widget calls

Things an app does to one widget, without a theme tag or a subclass (`<widgetbox/widget.hpp>`):

- **Style from code**: `setStylePatch(part, states, StylePatch)` (or `setStylePatch(patch)` for the widget itself in every state) wins over the theme and the code skins, keyed by part and state like `setSkin`; `std::nullopt` removes an entry, `clearStylePatches()` all of them.
- **Signals**: `resized` (a `Size`, when a layout pass changes the widget's size; the root's is its window's resize signal) and `hoverChanged` (`true` when the hover enters the widget's subtree, `false` when it leaves). Both run after the layout or the event, so a handler may change the tree.
- **Clicks without a subclass**: `setInteractive(true)` makes a plain widget focusable and gives it `activated` (a click, Enter, Space or gamepad A), `doubleClicked` and `secondaryClicked` (a right click or a touch long press); widgets that already take input (Button, TextField, the item views...) emit them too.
- **Per frame**: `onTick([](float dt) { ...; return keepGoing; })` runs every update until the handler returns false.
- **Cursor and focus**: `setCursor(wb::PlatformBackend::Cursor::Grab)` and `setFocusable(true)` override `cursor()` and `focusable()`; `std::nullopt` goes back to them. The cursors for apps include `Wait`, `Progress`, `Crosshair`, `Grab` and `Grabbing` (SDL3 shows the last two as its hand and move cursors).
- **Tree queries**: `findChild<wb::Slider>("volume")` and `findChildren<T>()` (depth-first, by type and an optional tag), `isAncestorOf(w)`, `hasFocusWithin()` and `hasHoverWithin()`.
- **Design resolution**: `AppOptions::designSize` (with `designFit`, a `wb::ScaleFit`) keeps the user scale fitted to the main window, so a UI laid out for 1920 x 1080 fills any window; `wb::fitScale` computes it for other windows.

```cpp
auto& warning = root.add<wb::Label>("Low battery");
warning.setStylePatch(wb::StylePatch{.foreground = wb::Color{230, 80, 60, 255}});
root.resized.connect([&](wb::Size s) { sidebar.setVisible(s.w >= 900); });
spinner.onTick([&](float dt) { angle += dt; spinner.invalidatePaint(); return loading; });
```

### Popups and tooltips

Popups, the Dropdown's list and tooltips live in each window's overlay (`Window::overlay()`), above the root. A `wb::Popup` opens next to an anchor (`popup.open(anchor, wb::Placement::Below)`), flips to the other side when it does not fit, and closes on `close()`, a press outside, Escape, Back or gamepad B. A tooltip is one call: `button.setTooltip("Saves the file")` shows it after the pointer rests on the widget; `setTooltip(wb::RichText)` shows rich text, `setTooltipContent(factory)` any widget built when it opens, and `Window::showTooltip(anchor)` and `hideTooltip()` open and close one from code, with no hover. Popups and tooltips stay inside their window: they are clamped into it and never become OS windows of their own, so a popup near the edge of a small window is shortened or moved rather than drawn outside it.

### Editor chrome and services

WidgetBox has the pieces an editor's frame needs. Every one of them lives in `widgetbox::core` (headers in `include/widgetbox/`, no new CMake target): core's input and focus routing calls into menus and the modal stack, so they cannot sit in a library above it. Docking and the editing widgets and file dialogs are in core too, so the whole editor kit is in `widgetbox::core`.

Services:

- **Commands** (`<widgetbox/command.hpp>`): `ctx.commands().add("file.save", "&Save", wb::Shortcut::parse("Primary+S"))` makes a `Command` with a label, a shortcut, enabled, checked and radio-group state and an icon, which menus, toolbars and key bindings share. `Primary` is Ctrl, or Cmd on Apple; key and pointer events carry the same rule as `Modifiers::primary`, for a widget's own handling. Shortcuts and raw `bindKey` bindings are scoped to the application, a window or a widget subtree. `Window::performEdit` and `canPerformEdit` make an app's Edit menu work on the focused text ([editing widgets guide, section 5](docs/guides/editing-widgets.md#an-edit-menu-for-the-whole-app)).
- **Undo** (`<widgetbox/undo.hpp>`): `UndoStack` with merging, macros, a limit and a clean state; `bindUndoCommands(stack, undo, redo)` keeps two commands' enabled state and labels ("Undo New document") in step with it.
- **Editor density**: `themes::editorDark()` and `themes::editorLight()` (smaller type, radii and padding; the density tokens are in the [theming guide](docs/guides/theming.md)).
- **Layout and text performance**: a change re-measures only the changed widget's ancestors (`measureCached`/`arrangeCached`), and painting the same labels again reuses their shaped text (`TextCache`). `Widget::insert` and `moveTo` reparent widgets.

Widgets:

- **Menu** and **MenuBar** (`<widgetbox/menu.hpp>`): menus of command items, plain actions, submenus, checkable and radio items and separators, with shortcuts shown, `&` mnemonics and full keyboard navigation. The bar opens its menus by click, F10 or Alt plus a title's mnemonic, and switches menus by hover or Left/Right. The mnemonics fire while a TextField has focus (the field does not consume Alt+A, C, V, X, Z or Space, nor other Alt letters), and are off in Apple modifier mode (`Context::appleModifiers()`, Cmd as Primary). On some platforms the letter may also arrive as typed text in the field: that is unchecked for SDL3 on Linux, pending a hardware check; while a menu has focus Alt plus a mnemonic does not switch bar menus (Left and Right do). A context menu is `widget.setContextMenu(&menu)`: it opens on the right-button press, or the Menu key or Shift+F10 on the focused widget (with nothing focused those two keys do nothing), and its `aboutToOpen` target is the clicked (or focused) widget.
- **Toolbar** and **ToolButton** (`<widgetbox/toolbar.hpp>`): buttons bound to commands (icon, text or both; the tooltip shows the shortcut), one Tab stop with arrow-key roving, wrapped when it runs out of room, or with an overflow chevron at its end whose menu lists the tool buttons that do not fit.
- **Splitter** (`<widgetbox/splitter.hpp>`): horizontal or vertical panes with draggable handles, minimum sizes and stretch-weighted resizing; it remembers the desired proportions, so shrinking the window below the minimums and growing it back restores them. Keyboard resizing came with docking.
- **Dialog** (`<widgetbox/dialog.hpp>`): a modal card over a scrim in the window's overlay, with a default button, Escape to reject, a focus trap and a `finished(result)` signal; `showMessage(window, title, text, buttons, done)` builds one in a call, and `confirm`, `askText`, `askNumber` and `askChoice` ask a yes/no question, a text, a number or a choice, with OK disabled while the value is invalid. While a modal is open, application- and window-scoped key bindings (with them F10 and the menu bar's Alt mnemonics) do not fire; widget-scoped bindings inside the dialog do. Enter in a TextField inside a dialog submits the field only (the field consumes it); with focus on the dialog itself Enter clicks the default button, and a focused button, checkbox, radio, dropdown or tool button activates as usual.
- **Toasts** (`<widgetbox/toast.hpp>`): `notify(window, "Saved", {.kind = wb::ToastKind::Success})` stacks a timed notification (at the bottom right, or bottom left in a right-to-left layout, unless `setToastPlacement(window, placement)` anchors the stack elsewhere), paused while hovered, with an optional action button. Toasts stay clickable above an open dialog but never take focus. A press on a toast while a menu is open closes the menu and is consumed, as a press anywhere outside the menu is.

```cpp
wb::Command& save = ctx.commands().add("file.save", "&Save", wb::Shortcut::parse("Primary+S"));
save.onTriggered([&] { wb::notify(win, "Saved", {.kind = wb::ToastKind::Success}); });
auto& bar = win.root().add<wb::Column>().add<wb::MenuBar>();
bar.addMenu("&File").addCommand(save);
```

### Virtualized views

The data views' virtualization core has a list and a tree that stay smooth at 100 000 rows. It all lives in `widgetbox::core`. The table, the thumbnail grid and drag and drop are below.

- **Models** (`<widgetbox/item_model.hpp>`): abstract `ListModel` and `TreeModel` classes that a host derives from. They are held by `std::shared_ptr`, so a view keeps its model alive and several views can share one. They emit incremental change signals (rows inserted, removed, moved or changed, and reset). Two models are ready-made: `StringListModel`, and `TreeStore` (stable ids). A model can disable single rows (`enabled`). An `ItemKey` names a row: the row index in a list (it shifts on insert, remove and move), the model's id in a tree. `ItemSelection` (`<widgetbox/item_selection.hpp>`) stores keys as ranges, so selecting 100 000 rows is cheap.
- **ListView** and **TreeView** (`<widgetbox/list_view.hpp>`, `<widgetbox/tree_view.hpp>`, on `ItemView` in `<widgetbox/item_view.hpp>`):
  - **Rows.** Only the visible rows, plus a small overscan, exist as pooled `ViewItem` widgets, and scrolling rebinds them to other rows. An `ItemDelegate` (`create` once per pooled item, `bind` per row) gives rows any content. All rows have one height (`setRowHeight`, or derived from the row style), unless a function of yours gives each row its own (`setRowHeights`) or the view measures each row's delegate content (`setRowSizing(wb::RowSizing::Measured)`). Both are on `TableView` too.
  - **Selection.** `SelectionMode::NoSelection`, `Single` (default) or `Multi`, with click, Shift-click and Primary-click.
  - **Keyboard.** Up/Down, Home/End and PageUp/PageDown, with Shift and Primary; Primary+A selects all and Space selects; type-ahead.
  - **Gamepad.** The D-pad moves, A activates.
  - **Activation.** Enter, A or a double click emits `activated`.
  - **Signals.** `selectionChanged`, `currentChanged` (a `std::optional<ItemKey>`: `nullopt` when no row is current any more) and `activated`. On a touch screen a tap selects on release, and a pan never selects.
  - **Editing in place.** With `setEditable(true)`, F2 edits the current row's text in a field over it (`beginEdit` from code, a double click with `setEditOnDoubleClick`). The model accepts or refuses the text (`canEdit`, `commitEdit`). Off by default; `GridView` and the cells of a `TableView` have it too.
  - **Context menus.** A view's context menu (`setContextMenu`) opens on a right click at the clicked row (which it selects first), and on the Menu key or Shift+F10 at the current row.
  - **TreeView.** It expands lazily (`expanding` is emitted before a node's children are read, so a lazy model can fill them in), remembers expansion per key, and reads only the children it shows. Right and Left expand, collapse and move between parent and child (the other way round in a right-to-left layout), and the branch arrow toggles (with Alt, the whole subtree).
- **Scrolling** (`<widgetbox/scroll_area.hpp>`):
  - **Keyboard scrolling.** `setKeyboardScroll(wb::KeyboardScroll::Auto)` is the default. A ScrollArea that overflows and has no focusable descendant becomes a Tab stop. A mouse or pen press on it, its scrollbars included, focuses it. While it has focus, the unmodified arrow keys and the D-pad scroll it; modified ones are left to shortcuts. `Always` and `Never` override this.
  - **Kinetic scrolling.** A touch pan released fast keeps scrolling with exponential decay. A tap stops the fling and clicks nothing.
  - **Revealing.** `scrollIntoView`, `scrollToChild`, `scrollToIndex` and `TextEdit::revealPosition` take a `wb::RevealAlign` (`Nearest`, the default least scroll, or `Start`, `Center`, `End`), and a reveal asked for before a view has a size, or before a model has the row, waits for a layout that can carry it out. See the [layout guide](docs/guides/layout.md#revealing).
- **Input:** `PointerEvent` carries `clicks` (the platform's click count on a Down; SDL3 fills it from the OS double-click settings) and `mods`. When the platform does not count, as with touch, the window counts within `Context::doubleClickInterval()` (default 0.5 s), touch by pointer type rather than by finger.
- **Layout:** `Context` runs a second layout round in the same update for windows that an `afterLayout()` hook invalidated, so rows bound there show without a blank frame.

```cpp
auto names = std::make_shared<wb::StringListModel>(std::vector<std::string>{"Alpha", "Beta", "Gamma"});
auto& list = root.add<wb::ListView>();
list.setModel(names).setSelectionMode(wb::SelectionMode::Multi);
list.onActivated([&](wb::ItemKey row) { std::printf("open %s\n", names->at(row).c_str()); });
```

The `widgetbox_data_views` example (an asset browser, see [Tables, thumbnail grids, drag and drop](#tables-thumbnail-grids-drag-and-drop)) keeps a list of 100 000 rows with a context menu bound to commands; its selected rows drag to another place in the list. Known limits:

- With measured rows (`RowSizing::Measured`) a row that has not been on screen yet has an estimated height, so the scroll bar's thumb changes a little while you scroll to new rows.
- Offsets are floats in layout units, so a list beyond about 400 000 rows of 20 units loses sub-unit row placement, with rows of one height or of many.
- A tree `reset` keeps the remembered expansion, because its ids are stable; `setModel` forgets it.

### Tables, thumbnail grids, drag and drop

The data views are completed by tables and thumbnail grids, with one drag-and-drop framework, again all in `widgetbox::core`.

- **TableView** (`<widgetbox/table_view.hpp>`): a sticky `TableHeader` above a virtualized `TableBody` (siblings, so the header never scrolls away), showing a `ListModel`'s columns. Columns are `TableColumn` descriptions (title, width, minimum width, alignment, the model column, an optional `less` comparator, an optional per-cell `ItemDelegate`, and a `ColumnSizing`: a Fixed width, FitContent from the title and cells, or a Stretch share of the rest by weight). Drag a section's edge to resize it (a double click fits it), drag a section to move the column, click it to sort. Sorting is a view-side permutation: keys stay model rows, so the selection and current row follow their data, and rows inserted while sorted land in sorted position. Without a comparator a column sorts by `naturalLess` ("file2" before "file10"). The last column stretches to the viewport by default when no column is Stretch; wider columns scroll horizontally with the header in step. A column's optional `id` names it whatever its place (`columnIndex`), and `layoutState` / `restoreLayoutState` save and restore the order, widths, visibility and sort (see [docs/guides/editing-widgets.md](docs/guides/editing-widgets.md)). `setVisibleRows` gives it a natural height of N rows and `setScrollbarGutter` keeps room for the body's scrollbar, with the header in line (see [docs/guides/layout.md](docs/guides/layout.md)). `body()` gives the rest of the `ItemView` API.
- **GridView** (`<widgetbox/grid_view.hpp>`): a virtualized thumbnail grid of a `ListModel`'s column 0 (icon above, text below), flowing `setCellSize` cells `setCellSpacing` apart into as many columns as fit (with `setMinCellWidth` the cells widen to fill the row exactly, and `setCellHeightForWidth` sizes them from their width; `setVisibleRows` and `setScrollbarGutter` as for the other item views, see [docs/guides/layout.md](docs/guides/layout.md)), with 2D keyboard navigation and marquee (rubber-band) selection in `Multi` mode. A resize keeps the first visible row at the top. Icons with `monochrome = false` draw in their own colours, so `Context::createTexture` thumbnails work as they are.
- **Drag and drop** (`<widgetbox/drag_drop.hpp>`): one session per Context. `widget.setDragSource(prepare)` makes any widget a source (a mouse or pen press that moves 4 units; on touch a long press, so a quick swipe still pans), `widget.setDropHandler({over, leave, drop})` makes any widget a target, and subclasses use the protected `dragOver`, `dragLeave`, `drop` and `startDrag`. A `DragData` carries text by format, in-app values (`std::any`) and files. The proposed action is Move, Copy with Ctrl, Link with Ctrl+Shift; on Apple, Option copies and Option+Cmd links. A preview follows the pointer and the cursor shows `NotAllowed` where nothing accepts; Escape (Back on Android, B on a gamepad) cancels; scroll areas auto-scroll near their edges (`ScrollArea::autoScroll`). The source's `DragOptions::finished` gets a `DragResult`: the action taken, the window the drag ended over (null outside every window) and, where the platform reports window positions, that point on the desktop.
- **Item views as sources and targets**: `setDragEnabled(true)` drags a view's selected rows (`kItemsFormat`, a `DraggedItems` value, plus their texts), and `setDropEnabled(true)` shows a drop indicator between rows or on an item and emits `dropped` with a `DropPosition` (a tree's parent and child index); the host changes the model. A `StringListModel` takes a drop of several rows with `moveRows`, and a `TreeStore` with `moveItems`, which keep the selection and the expansion. While a drag runs, the source view keeps its `DraggedItems` keys on the same data when the model changes (rows inserted or removed above shift them, removed rows leave; a model reset cancels the drag). A sorted table refuses reorders of its own rows by default (the sort would put them back); drops on its rows and a host's own filter still work.
- **Between windows and from the OS**: where the platform reports window positions (`PlatformBackend::windowOrigin`, `windowScale` and `windowAt`, in one global desktop space; implemented by the SDL3 backend except on Wayland), a drag crosses into another window of the same Context, also between displays of different scales. Files and text dropped from other apps arrive as `OsDropEvent`s and run the same session (`DragEvent::fromOs`). Dragging out to other apps is not supported.

```cpp
auto& table = root.add<wb::TableView>();
table.setModel(model).setSelectionMode(wb::SelectionMode::Multi).setDragEnabled(true);
table.addColumn({.title = "Name", .width = 220});
table.addColumn({.title = "Size", .align = wb::Align::End, .less = bySize});
field.setDropHandler({
    .over = [](const wb::DragEvent& e) { return e.data.has(wb::kTextFormat) ? wb::DropAction::Copy : wb::DropAction::Ignore; },
    .drop = [&](const wb::DragEvent& e, wb::DropAction) { field.setText(std::string(*e.data.text(wb::kTextFormat))); return true; },
});
```

The `widgetbox_data_views` example is an asset browser built only from these blocks: a folder tree (folders reorder by drag, assets dropped on a folder move into it, and the status line counts the current folder's assets), a grid or table of 100 000 assets with colour thumbnails, and an inspector field that takes asset drags and files from the OS. In the table, names and types are edited in place (F2 or a double click), and Save Layout and Restore Layout keep its columns and sort. A feed of 2000 posts has rows as high as their text.

### Docking in a window

<img src="docs/images/editor_shell.png" alt="The editor shell: docked hierarchy, scene, project and inspector panels" width="720">

WidgetBox has Unity-like docking inside one window, again all in `widgetbox::core` (the dock drag runs through core's drag session and input routing). Tear-off into OS windows and re-docking across them are below.

- **TabBar** and **TabView** (`<widgetbox/tab_bar.hpp>`): general tabs, usable without docking. Tabs with an icon, a close button and a tooltip; single tabs can be disabled; reorder by dragging, drag-out (`dragStarting`), shrinking towards a minimum width, then a scrolling strip with an overflow menu listing every tab; a touch long press drags, a swipe scrolls. A `TabView` pairs a bar with pages; Ctrl+Tab, Ctrl+Shift+Tab, Ctrl+PageDown and Ctrl+PageUp cycle them (physical Ctrl on every platform).
- **Dock layout model** (`<widgetbox/dock_layout.hpp>`): `DockLayout` is plain data (a main tree of horizontal and vertical splits with weights and tab stacks, floating areas, closed panels with their state, the maximised panel) with pure operations (`dockPanelsAt`, `floatDockPanels`, `normalizeDock`, ...) and a text format, `serializeDockLayout` and `parseDockLayout`.
- **DockSpace, DockArea, DockStack, DockPanel, DockFrame** (`<widgetbox/dock.hpp>`): `space.addPanel("scene", "Scene", {"hierarchy", wb::DockSide::Right, 0.75f})` makes a `DockPanel` (a vertical box: add its content to it) docked beside another panel. The DockSpace rebuilds its stacks and `Splitter`s (tagged `dock`) from the model after every change, moving panels with `moveTo`, so their content, state and focus survive. Drag a tab (or a stack's empty tab-strip area, for the whole stack) onto a tab bar, a stack's centre or sides, the area's edge or the explicit markers, with a live preview; release it over no target to float it in a `DockFrame` (moved by its empty tab strip, resized by its edges and corners, docked back by dropping on a marker while it moves, or by "Dock Back"). Escape cancels a drag, a move or a resize. A double click on a tab maximises its panel; the tab menu offers Maximize/Restore, Float, Dock Back, Dock To... and Close (`setTabMenuBuilder` replaces it). Panels can be closed (`setCanClose` may refuse), shown again where they were (`showPanel`), made non-closable or non-floatable.
- **Layouts as text**: `space.saveLayout()` returns the layout with each panel's `setStateSaver` output; `space.restoreLayout(text, &errors)` applies it, reusing the widgets of unchanged parts, or refuses it with line-numbered errors and changes nothing. Ids with no registered panel are kept as placeholders (a panel added later with that id lands there); `setDefaultPlacement` says where a closed panel with no remembered place goes back.
- **Toolbar overflow** (`<widgetbox/toolbar.hpp>`): without wrap, a `ToolbarOverflow` chevron replaces the tool buttons that do not fit and opens a menu of their commands (Enter, Space, Down or a click).
- **Press-drag-release menus**: a press on a menu bar title (or a right press opening a context menu) can be dragged into the menu and released on an item to activate it. This holds for any `Menu` opened from a pointer Down handler: the menu takes the press, so the pressed widget gets `PointerAction::Cancel` instead of the Up, and no click. A widget that opens a menu on Down should not also expect its own click.
- **Splitter keyboard**: `focusHandle(i)` (or `setTabStop(true)` and Tab) focuses a handle; the arrow keys move it by `kKeyStep`, PageUp and PageDown by `kKeyPageStep`, Home and End to the limits. A pane shown again gets its desired size back, and an un-hovered handle fades out.
- **Cursor ownership**: while a mouse or pen press is captured, its window shows the capturer's cursor wherever the pointer goes (a splitter handle or frame edge dragged past its widget keeps its resize cursor).

The layout format, one item per line with two spaces of indentation per level (`#` comments allowed):

```text
dock 1
main
  split horizontal 0.2000 0.8000
    tabs current=hierarchy
      panel hierarchy state="expanded=1"
    split vertical 0.7000 0.3000
      tabs current=scene
        panel scene
        panel game
      tabs
        panel project
float x=600 y=120 w=320 h=240
  tabs
    panel console
closed inspector
maximized scene
```

Weights are written with four decimals, rects as integers in the window's layout units, ids bare (`[A-Za-z0-9_.:/-]`) or double-quoted. Unknown keys are ignored, an unknown line keyword skips its block with a warning, a higher version parses with a warning, and nesting is limited to `kMaxDockDepth` (64) levels.

```cpp
auto& space = root.add<wb::DockSpace>();
wb::DockPanel& scene = space.addPanel("scene", "Scene");
scene.setClosable(false);
scene.add<wb::Label>("Scene view");
space.addPanel("console", "Console", {"scene", wb::DockSide::Bottom, 0.3f}).add<wb::Label>("Ready");
std::string saved = space.saveLayout();  // later: space.restoreLayout(saved);
```

The `widgetbox_editor_shell` example is a docked editor: Unity's default panels (Hierarchy with a tree, Scene and Game, Inspector, Project and Console, and a Notes panel), a Window menu with a checkable item per panel, Save, Load and Reset Layout in the View menu (saved to `layout.wbdock` in the app's preferences folder), a Language menu there (English and French), and a toolbar in a narrow panel showing its overflow menu.

### Tear-off into OS windows

Panels can leave the main window, Unity-style, again all in `widgetbox::core` (only `src/sdl3/` touches SDL). It works in embedded mode too, through optional platform capabilities with documented fallbacks.

- **Tear-off** (`<widgetbox/dock.hpp>`): `DockPanel::setDetachable(true)` opts a panel in. A dock drag released over no target (inside the window or outside it), `floatPanel` and the tab menu's Float put detachable panels in their own OS window: a detached `Window` (`DockSpace::floatWindows()`) whose root holds a floating `DockArea` (`DockArea::osWindow()`), titled after its current panel, opened where the pointer was released. The focused widget keeps focus in the new window, which is raised. Outside every window the drag's ghost is a window-sized borderless OS window that follows the cursor. A panel that is not detachable, or a platform without extra windows, floats in a `DockFrame`.
- **Re-docking across windows**: a tab (or a float's whole tab strip) drags into the stacks of any window of the Context, each window showing its own drop overlay; resting over a window for `DockSpace::kDockRaiseDelay` (0.4 s) raises it; a float window emptied by a drop goes. "Dock To..." in the tab menu (`DockSpace::beginDockTo`) is a pick mode: move into any window and click a target (Escape or a click on nothing changes nothing). "Dock Back" works from OS floats.
- **Closing a float window** runs `DockSpace::floatCloseAction()`: `FloatClose::ClosePanels` (the default, as in Unity: each closable panel is closed, asking its `setCanClose`; a panel that is not closable, or whose `canClose` refuses, docks back instead, and the window goes) or `FloatClose::DockBack`. Destroying a float window directly (`ctx.destroyWindow`) parks its panels as closed without asking `canClose` (each emits `closed` at the next update; `showPanel` brings it back), so references to them stay valid.
- **Layouts with OS windows**: an OS float saves as `float x=<x> y=<y> w=<w> h=<h> os desktop=<dx>,<dy>`, read from the live window (where the user moved and resized it). `restoreLayout` re-creates it at its desktop point, moved onto the nearest display (inset by `DockSpace::kRestoreInset`) when the saved one is gone; restoring the same layout again keeps the same windows. Without extra windows the same text restores as frames and saves back unchanged.
- **Drag session** (`<widgetbox/drag_drop.hpp>`): outside every window the preview moves into a Preview OS window of `DragOptions::previewSize`; the session captures the pointer where the platform can; `Context::startStickyDrag` and `dragSticky()` start a drag with no button held that drops on the next click (the pick mode). The cursor of a captured press is owned Context-wide.
- **Platform capabilities** (`<widgetbox/backend.hpp>`): `PlatformBackend::capabilities()` reports `windowPositions`, `moveWindows`, `raiseWindows`, `previewWindows`, `globalPointer`, `pointerCapture` and `displays`; `WindowKind::Preview` windows are borderless, always on top and never focused or targeted. `wb::sdl3::Platform` keeps a stacking order (raise sequence) so `windowAt` answers the window the user sees on top.

| Platform | Capabilities | What tear-off does |
|---|---|---|
| Windows, macOS, X11 (`wb::sdl3::Platform`) | all | The full path: a ghost outside the windows, the window opens at the release point, cross-window re-dock, raise on hover, layouts with desktop positions across displays. The tests run it under SDL's offscreen driver; real X11, Windows and macOS sessions are not yet verified. |
| Wayland (`wb::sdl3::Platform`) | `raiseWindows` only (no window positions) | The compositor places a torn-off window; the drag preview stays inside the windows; a tab dragged out of a float continues as the pick mode, and Dock Back and Dock To re-dock; saved floats have no desktop point, and the compositor places restored ones. A manual checklist covers it (not yet run). |
| Android, iOS | none (no extra windows) | Floating frames inside the main window; a long press drags a tab ([docking on phones](docs/guides/mobile.md)). |
| Embedded hosts | what the host's adapter implements | See [what a platform adapter implements](docs/guides/embedding-sdl3.md#tear-off-what-a-platform-adapter-implements); without extra windows, frames. |

The `widgetbox_editor_shell` example makes Inspector, Console and Project detachable and adds "Dock To..." to its Window menu.

### Editing widgets and file dialogs

WidgetBox has the widgets an inspector and a desktop tool edit values with, each usable on its own, and file dialogs drawn by WidgetBox. It all lives in `widgetbox::core`; only `wb::sdl3::FileSystem` and `wb::App::fileSystem()` (which call SDL) are in `widgetbox::sdl3`. The [editing widgets guide](docs/guides/editing-widgets.md) covers edit sessions, scrubbing, number text, the ComboBox's rules, the colour model, paths and writing a `FileSystem`. On the desktop, `AppOptions::nativeFileDialogs` shows the system's own open, save and folder dialogs instead ([windows guide](docs/guides/windows.md), section 6).

- **Edit sessions**: every value widget reports a gesture as `editBegun`, its value signals, then `editEnded(bool committed)`, so a scrub, a typed entry or a colour drag is one undo entry; Escape cancels it and restores the value.
- **NumberField** and **DragLabel** (`<widgetbox/number_field.hpp>`): Unity-style numeric drag fields. Drag the field (or a `DragLabel` beside it) sideways to scrub it (Shift faster, Alt slower; touch scrubs on a horizontal drag and leaves vertical ones to the scroll area), click it to type a number or an expression (`2*8`; other characters are refused); a range, a step, integers, decimals, a prefix ("X"), a suffix ("px") and a mixed state for multi-object editing. Numbers are parsed and written locale-free (a ',' is a decimal point), and a field never holds NaN or infinity.
- **ComboBox** (`<widgetbox/combo_box.hpp>`): an editable drop-down whose list filters as you type (`Contains`, `Prefix` or `ShowAll`) and never takes focus from the field; `itemChosen` and `committed`; `setCustomTextAllowed(false)` keeps the text to the items.
- **ColorPicker** and **ColorButton** (`<widgetbox/color_picker.hpp>`): a saturation-value area, hue and alpha strips, old and new previews, hex, RGB or HSV fields and the host's swatches, with HDR colours (`ColorF`, an intensity in stops); `ColorButton` opens one in a popup as one session (Escape there cancels the whole colour edit). `Painter::fillGradient` draws the gradients with no texture.
- **Form additions**: `TextField::setPassword`, text input rules (`setMaxLength`, `setInputFilter`, `setValidator`, `rejected`) on TextField and TextEdit, `TextField::setReadOnly`, `TextField::committed` for a finished edit, a TextField's edit menu (a right-click) with `undo`, `cut`, `copy` and `paste` for code, keyboard kinds (`setInputKind`, `setCapitalization`, `setAutocorrect`) and Enter actions (`setReturnAction`, `setReturnKey`; see TextField above), `Checkbox::setIndeterminate` (mixed booleans), `ProgressBar::setIndeterminate`, `Slider::setOrientation(wb::Orientation::Vertical)`, movable, resizable dialogs (`Dialog::setMovable`, `setResizable`, `setCardSize`), and the input dialogs (`askText`, `askNumber`, `askChoice`, `confirm`).
- **Buttons and switches**: Button content alignment, a trailing icon and checkable (toggle) buttons, `ButtonGroup` (`<widgetbox/button_group.hpp>`) for segmented controls and mode buttons, and `Switch`, an on/off switch.
- **Dates and times**: `Date` and `TimeOfDay` values with English names that apps replace (`<widgetbox/date_time.hpp>`), the `Calendar` month grid (`<widgetbox/calendar.hpp>`), and `DateField` (a typed date with a calendar popup) and `TimeField` (segments: hours, minutes, seconds, AM/PM) in `<widgetbox/date_field.hpp>`. Both can be empty and take a range.
- **Paths** (`<widgetbox/path.hpp>`): lexical helpers (`normalizePath`, `joinPath`, `parentPath`, `isPathWithin`, `matchesFilePattern`, ...) that take a `PathStyle`, so Windows rules (case, trailing dots, device names, streams, 8.3 names) are tested on every host. Theme file roots are confined through them.
- **File systems** (`<widgetbox/file_system.hpp>`): the `FileSystem` interface (places, `stat`, a `listDirectory` that may answer later through `Context::post`, `makeDirectory`, `formatTime`, and `showSystemPicker`, the hand-off to a system picker on phones), `MemoryFileSystem` for tests and virtual or asset file systems, and the desktop `wb::sdl3::FileSystem` (`app.fileSystem()`).
- **File dialogs** (`<widgetbox/file_dialog.hpp>`): `openFileDialog(window, fs, options, done)` opens Open, Open Multiple, Save or Select Folder dialogs with filters, places, a sortable table (folders first), an editable path, history, New Folder and an overwrite question; it is movable, resizable and operable from the keyboard.

```cpp
auto& x = inspector.add<wb::NumberField>(0.0);
x.setPrefix("X").onEditEnded([&](bool committed) { if (committed) apply(x.value()); });
inspector.add<wb::ColorButton>(wb::ColorF{1, 0.5f, 0, 1}).onColorChanged([](wb::ColorF c) { preview(c); });
wb::openFileDialog(win, app.fileSystem(),
                   {.mode = wb::FileDialogMode::Save, .filters = {{"Scenes", {"*.scene"}}},
                    .defaultExtension = ".scene"},
                   [](const wb::FileDialogResult& r) { if (r.accepted) save(r.paths.front()); });
```

The `widgetbox_editor_shell` example's File > Open... and Save As... show the file dialog, and its Inspector (a property grid) is built from these widgets; the `widgetbox_theme_switcher` example shows one of each in both colour schemes.

### The property grid and inspector adapters

WidgetBox has an inspector that grows with the host's engine, in `widgetbox::core`. WidgetBox owns no reflection system: the host describes its types, by hand or with a small optional helper. The [inspector guide](docs/guides/inspector.md) covers descriptors, multi-object editing, edit transactions and undo, custom editors, drops, arrays and `PropertyClass`.

- **The model** (`<widgetbox/property.hpp>`): a `PropertySet` of `PropertyDesc`s, each a name, a type (Bool, Int, Float, String, Enum, Flags, Color, Vector, Path, Object, Array, Custom), a getter and a setter over the objects of a selection (by index), and metadata (category, tooltip, range, step, enum items, file filters, HDR, suggestions, a default value, ...). Values travel as a `PropertyValue` variant, with text forms for Copy and Paste.
- **PropertyGrid** (`<widgetbox/property_grid.hpp>`): a search field above collapsible categories of rows, each the name (a `DragLabel` that scrubs numbers) and a fitting editor. Several objects at once, with mixed values shown where they differ (per vector component and per flag bit); nested objects and arrays with add, remove, reorder by dragging a grip, and paging; custom editors for host types (`setEditor`), which can also replace any built-in one, or for one property (`PropertyDesc::editorFactory`); validators that refuse a value with a reason (`meta.validate`: nothing is set and the editor says why); drops onto fields (an asset onto a reference, `meta.acceptDrop`); a row menu with Copy, Paste and Reset to Default. Each gesture (a scrub, a typed entry, a colour session, an array change) is one edit transaction, and one entry of an `UndoStack` given with `setUndoStack`. Host callbacks may throw, re-enter or remove the grid.
- **PropertyClass<T>** (`<widgetbox/property_class.hpp>`): registers a C++ type member by member (`field`, `property`, `object`, `array`, `editor`) and binds objects of it as a `PropertySet`.

```cpp
// With PropertyClass:
wb::PropertyClass<Light> light;
light.field("intensity", &Light::intensity, {.minimum = 0, .maximum = 10})
     .field("color", &Light::color, {.hdr = true})
     .field("castShadows", &Light::castShadows);
auto& grid = inspector.add<wb::PropertyGrid>();
grid.setUndoStack(&history).setFileSystem(app.fileSystem());
grid.setProperties(light.bind({&keyLight, &fillLight}));  // both at once; differences show a dash

// By hand: one descriptor, its getter and setter over a copy of the selection (undo entries
// call them after the selection changed, so they must not read the live one).
wb::PropertyDesc speed{.id = "speed", .type = wb::PropertyType::Float,
                       .meta = {.category = "Movement", .minimum = 0, .maximum = 50}};
speed.get = [sel = selected](std::size_t o) { return wb::PropertyValue(double(sel[o]->speed)); };
speed.set = [sel = selected](std::size_t o, const wb::PropertyValue& v) { sel[o]->speed = float(std::get<double>(v)); };
grid.setProperties({.objects = selected.size(), .properties = {speed}});
```

The `widgetbox_editor_shell` example's Inspector is a property grid of the objects selected in its Hierarchy (Multi selection), described with `PropertyClass<SceneObject>`: a host `Vec3`, an enum, flags, tags, a nested light and an array of lights, a mesh path that takes assets dragged from the Project panel, and a host "curve" editor; every edit is one entry of the shell's undo stack.

### The text editor

WidgetBox has a general multi-line text editor, usable on its own for logs, consoles, notes and descriptions, in `widgetbox::core`. The [TextEdit guide](docs/guides/text-edit.md) covers the document model, undo, the keys and gestures, read-only logs, wrapping, search syntax and its limits, the find bar and the statistics.

- **TextDocument** (`<widgetbox/text_document.hpp>`): the text, stored in a piece table (a balanced tree of pieces over the loaded text and an append-only buffer, with line-start indexes), so edits cost O(log pieces) plus the bytes touched, also in large files. Positions are a line and a byte column in that line's UTF-8; lines end in `'\n'` (CR and CRLF are normalised on the way in, invalid UTF-8 becomes U+FFFD, and `textWithLineEndings()` writes the file's line ending back). Edits are batches of non-overlapping replacements (`applyEdits`), announced by `adjusting` (views map their selections) and then `changed`. It holds the undo history, with typing and deleting runs merged, explicit groups, a group limit and a byte limit; several views may share one document (`std::shared_ptr`) and its history.
- **TextEdit** (`<widgetbox/text_edit.hpp>`): a virtual `ScrollArea` view of a document that lays out and paints only the rows in view. IME composition, the clipboard, multiple cursors (Alt+click, Primary+D, Shift+Alt+Up/Down) and column selection (Alt+Shift+drag), undo and redo restoring the selections, Tab indenting (Primary+Tab leaves the editor), soft wrapping at the viewport's width by Unicode's line-breaking rules (`setWrapMode(wb::WrapMode::Viewport)`), a configurable tab width, a placeholder, and read-only mode. For logs, `appendLine` and `appendText` add at the end without touching the undo history and follow the tail, and `setLineLimit` drops the oldest lines.
- **Find and replace** (`<widgetbox/text_search.hpp>`, and TextEdit's find bar, `TextFindBar`): literal, case-sensitive, whole-word and regular-expression search. The regular expressions run on WidgetBox's own linear-time engine (a Pike VM: no backtracking, no recursion on the input, one line per match, a step budget), not `std::regex`. Primary+F opens the bar, Primary+H adds the replace row; the matches are found in budgeted slices across frames, the visible lines first; Replace All is one undo step. `findAll` and `findNext` also work on a document without a view.

```cpp
auto& console = panel.add<wb::TextEdit>();
console.setReadOnly(true).setLineLimit(10000).setWrapMode(wb::WrapMode::Viewport);
console.appendLine("Build started");  // keeps the undo history; follows the tail when at the bottom
console.appendLine("Compiling 12 files");  // each on a line of its own: the newest is last

auto& notes = panel.add<wb::TextEdit>("first line\nsecond line");
notes.setPlaceholder("Notes");
notes.onEdited([&] { markDirty(); });  // user edits only: never appendLine or setText
notes.setSearch("line", {.wholeWord = true});  // highlights the matches; Primary+F opens the bar
```

The `widgetbox_editor_shell` example's Console is a read-only TextEdit that receives its status messages, and its Notes panel (tabbed with Scene) is an editable one with the find bar; the `widgetbox_theme_switcher` example shows a TextEdit with its find bar open in both colour schemes, and the mobile smoke app builds and paints one on the device.

Right-to-left and mixed lines are put in reading order by Unicode's rules (UAX #9): Left and Right go the way they point, and `setTextDirection` fixes the direction where the text should not choose it ([TextEdit guide](docs/guides/text-edit.md), section 5).

Known gaps: in a TextEdit Arabic letters do not join across a direction mark or a cut in a very long line, and typing in a very long mixed line is slower. Search folds ASCII case only (full Unicode case folding needs tables; owned by core search), matches within one line, and has no search-in-selection. Apple-native text keys (Option+arrows, Cmd+arrows) are open for TextField and TextEdit together. On touch, `TextEdit` and `TextField` select on a long press (a touch hold), with drag handles and the edit bar ([gestures guide](docs/guides/gestures.md#9-long-press-context-menus-and-text)); a field that cannot take focus, such as a read-only log, does not take the hold. The extension hooks (styled ranges, decorations, gutters, folding, anchored pop-ups, input plug-ins) and the property grid's multi-line string editor are below.

### TextEdit's extension hooks

`TextEdit` has the public hooks a code editor is built from, in `widgetbox::core`; `widgetbox::code` (lexers, completion, diagnostics; below) is, apart from the phone keyboard's defaults, built from them alone, which a contract test checks. The [TextEdit guide](docs/guides/text-edit.md), sections 8 to 15, covers each hook's data model, mapping rules, theme classes and signals, and how to build a code module from them.

- **Push, not pull.** The host pushes data; the TextEdit stores it, moves it through every document change (before `changed`) and paints it. No host code runs in layout or paint. Everything is themed by class through the virtual types `TextSpan.<class>`, `TextDecoration.<class>` and `GutterMarker.<class>`.
- **Styled ranges** (`spanClass`, `spanLayer`, `setLineSpans`, `setSpanStyle`): foreground, background and font family (weight) per span, in prioritised layers; `visibleLines()` and `visibleLinesChanged` let a highlighter lex what is shown first.
- **Decorations** (`decorationLayer`, `setDecorations`): highlights, underlines, squiggles, strikes and boxes over document ranges, with tooltips.
- **Gutters** (`setLineNumbers`, `addGutter`, `setGutterMarker`, `gutterPressed`): line numbers and host marker columns (icons, text or dots).
- **Folding** (`setFoldRegions`, `fold`, `indentFoldRegions`): arrows in a folding column, Primary+Shift+`[` and `]`, a box after a folded line.
- **Anchored pop-ups, hover and the context menu** (`openPopupAt`, `caretRect`, `hoverRested`/`hoverEnded`, `viewChanged`, `contextMenuOpening`): completion lists, hover cards and signature hints follow their position through scrolls and edits; the TextEdit has its own Undo/Cut/Copy/Paste/Select All/Find menu that hosts extend.
- **Input plug-ins and the edit API** (`TextEditPlugin`, `addPlugin`, `applyEdits`, `insertText`, `typeText`): auto-indent, bracket pairing and completion keys see input first; their edits join the input's undo step.
- **The property grid's `"text"` editor**: a multi-line TextEdit for String rows that set the editor key `"text"` (the [inspector guide](docs/guides/inspector.md), section 5).

```cpp
edit.setLineNumbers(true).addGutter("breakpoints", 14);
const auto lsp = edit.decorationLayer("diagnostics");
edit.setDecorations(lsp, {{{{4, 8}, {4, 13}}, "error", wb::DecorationKind::Squiggle, "undefined name"}});
edit.setFoldRegions(wb::indentFoldRegions(edit.document()));
edit.addPlugin(std::make_shared<BracketPairer>());  // a wb::TextEditPlugin of the host's
```

The `widgetbox_editor_shell` example's Notes panel shows line numbers, a bookmarks gutter (with a host rule `GutterMarker.bookmark`), indentation folding refreshed after edits, and a highlighted, coloured TODO with a tooltip; its inspector's Description is the `"text"` editor. The `widgetbox_theme_switcher` example's TextEdit shows line numbers, gutter markers, a squiggle of each diagnostic class, a highlight, a box and a folded region in both colour schemes.

Known gaps: the line being composed by an IME is painted without spans (it is drawn plain and underlined, as TextField draws it); inline widgets and hints between characters (inlay hints, code lens), a minimap, per-span font sizes and italics, sticky scroll and split views inside one TextEdit are out of scope.

### The code module

`widgetbox::code` is an optional library (`option(WIDGETBOX_CODE ... ON)`, the package component `code`) that turns a `TextEdit` into a code editor, built from TextEdit's public hooks alone, apart from the phone keyboard's defaults; the toolkit is complete without it. The [code module guide](docs/guides/code.md) covers the lexers, the highlighter's algorithm and budgets, the editing plug-ins, the language-service interface (with a host service walked through), `CodeEditor`, snippets, theming and the limits.

- **Lexers** (`<widgetbox/code/lexer.hpp>`): hand-written, incremental, one line at a time (`lexLine(line, inState) -> outState`), for Lua 5.4, Python 3.12, C and C++26, and C# 12 (`luaLexer()`, `lexerForName("python")`, `lexerForPath("main.cpp")`); a public interface, so a variant such as Luau is the host's. No tree-sitter.
- **Highlighter**: re-lexes from an edited line until the lexer state matches again, the view first and the rest in idle slices of bounded lines and bytes, so typing in a 100 000-line file lexes a line.
- **Editing plug-ins**: auto-indent (with electric dedent), bracket and quote pairing, and line commands (Alt+Up/Down move, Primary+Shift+D duplicate, Primary+/ and Primary+Shift+/ comment toggles), each one undo step at every caret.
- **Language services** (`<widgetbox/code/language_service.hpp>`): the host's own completion, diagnostics, hover, signature help, go-to-definition and formatting sources (engine API symbols, say), asynchronous through `Reply<T>` callbacks that go stale and never stall the UI thread. The LSP client plugs into the same interface.
- **`CodeEditor`**: composes the above on a TextEdit with line numbers, folding by indentation, a completion list with LSP snippets and tab stops, squiggles and gutter markers, hover cards, a signature hint and the keys (Primary+Space, F12, Shift+Alt+F, F8). It embeds the monospace JetBrains Mono (SIL OFL 1.1) and registers it, so code looks right out of the box.

```cpp
#include <widgetbox/code.hpp>

auto& script = panel.add<wb::TextEdit>(source);
wb::code::CodeEditor code(script, {.uri = "file:///game/main.lua", .lexer = wb::code::luaLexer()});
code.addService(std::make_shared<EngineApiService>(ctx));  // a wb::code::LanguageService of the host's
```

The `widgetbox_editor_shell` example's Script panel is a Lua editor with a host service for a game's Engine API (completion with snippets, hover, signature help, go-to-definition and an unknown-member warning), driven by its smoke run through real input. The `widgetbox_theme_switcher` example's TextEdit is a C++ sample coloured by the theme files, and the mobile smoke app highlights a line of Lua on the phone (`WB_SMOKE code-ready`). Everything here runs on Android and iOS.

Known gaps: no semantic tokens, server folding ranges, code actions, rename, references, symbols, inlay hints or code lens (the hooks exist); no built-in formatter per language (formatting is a service's); the line being composed by an IME is drawn plain (as TextField draws it) and coloured again at the commit. The LSP client is below.

### The LSP client

`widgetbox::code` has a Language Server Protocol client, as a language service: a `CodeEditor` that adds it gets a language server's completion, diagnostics, hover, signature help, go-to-definition and whole-document formatting through the same lists, squiggles and cards as a host service. It works with clangd, Pyright, lua-language-server and the stdio C# servers (csharp-ls, OmniSharp); the user installs them. The [code module guide](docs/guides/code.md), section 13, covers starting a client, the presets, states and failures, restarting, the lifetime rule, the threading model, the limits and how a host writes another transport.

- **`LspClient`** (`<widgetbox/code/lsp_client.hpp>`): `LspClient::start(ctx, *app.processLauncher(), config)` launches the server and returns at once; one I/O thread per server talks JSON-RPC over the server's standard input and output, and every result is posted to the UI thread (at most 64 messages per update). A server that fails to start, crashes, hangs, floods, stops reading or writes malformed data never crashes or stalls the app: the client reports `Failed` with the cause and the server's last stderr line, answers its pending requests empty and clears its diagnostics. `shutdown()` stops it politely; the destructor never waits on the server for more than a bounded time.
- **Presets** (`<widgetbox/code/lsp_servers.hpp>`): `clangdServer`, `pyrightServer`, `luaLanguageServer`, `csharpLsServer`, `omniSharpServer`, and `serversForLanguage(id, root)` in the order to try them.
- **Transports** (`<widgetbox/code/lsp_transport.hpp>`): the client talks to an `LspTransport`; `stdioTransport` over a child process is built in, and a named-pipe transport can be added by a host without API changes.
- **Child processes** (`<widgetbox/process.hpp>`, core): the `ProcessLauncher` and `ChildProcess` interfaces (non-blocking pipes, kill, exit code), implemented by `wb::sdl3::ProcessLauncher` over `SDL_CreateProcessWithProperties` (`App::processLauncher()`). No OS call outside the SDL3 backend.
- **JSON and URIs** (`<widgetbox/code/json.hpp>`, `uri.hpp`): a strict, bounded, locale-independent JSON reader and writer, and `pathToUri`/`uriToPath`, built on every platform.
- **The editor shell**: with `WB_SHELL_LSP` naming a server program (and `WB_SHELL_LSP_ARGS` its options), the Script panel talks to that server, shows its state in the status line and offers "Restart Language Server"; its smoke test runs it against the test suite's fake server.

```cpp
#include <widgetbox/code.hpp>

wb::code::CodeEditor code(script, {.uri = wb::code::pathToUri(root + "/main.lua"), .lexer = wb::code::luaLexer()});
auto lua = wb::code::LspClient::start(app.context(), *app.processLauncher(), wb::code::luaLanguageServer(root));
code.addService(lua);  // destroy the client before the Context, or let the CodeEditor own it
```

Desktop only: on Android and iOS `WIDGETBOX_CODE_LSP` is forced OFF and `WB_CODE_HAS_LSP` is 0 (the rest of the code module runs there). The tests never need a real server: an in-process fake and a fake server executable cover the protocol, the failures and real child processes.

Known gaps: no named-pipe transport yet; no automatic restarts, multi-root workspaces, `didSave`, file watching, semantic tokens, code actions, rename, references, symbols, inlay hints, progress UI, `completionItem/resolve`, range formatting or pull diagnostics. Two TextEdits with different documents under one uri are not both served (the second waits until the first closes it).

### Animation

WidgetBox has motion for game UI and polished tools, with no relayout: a moving value repaints and nothing else. The [animation guide](docs/guides/animation.md) covers it all; the theme-file grammar is in the [theming guide](docs/guides/theming.md), section 6.

- **Transforms and opacity** on every widget (`setRenderTransform`, `setOpacity`; `<widgetbox/transform.hpp>`), applied at paint time around the layout. Drawing stays crisp: primitives and text are generated at the transformed scale (up to 16x), slides stay pixel-aligned and rotated edges are anti-aliased. Input follows the drawing: a click lands on a rotated or scaled button where it is drawn.
- **Animations** (`<widgetbox/animation.hpp>`, `<widgetbox/easing.hpp>`): keyframe tracks as plain data, an `Animator` driven by `Context::update(dt)` (time scale, redraw on demand, zero allocation per frame), handles, and a builder: `wb::animate(panel).slideFrom(wb::Edge::Left).fade(0, 1);`. The newest animation of a property wins. Style colours, radius and host properties (`setAnimatableProperty`) animate too; `Tween` and widget ticks serve custom widgets, and `Widget::onTick` runs a per-frame handler on any widget.
- **Triggers**: `on-appear`, `on-disappear` (exit animations: the widget leaves as a ghost, at most 5 s), `on-enter` and `on-leave`, in code (`StylePatch`) or a theme file's `@animation` blocks, retimed live by hot reload; `transition-ease` shapes state transitions.
- **HUD widgets** (`<widgetbox/hud.hpp>`): `ValueBar`, a health bar with a lagging damage bar and a heal bar, and `Counter`, a score that counts to each new value, with decimals, separators and m:ss or h:mm:ss time formats.

```cpp
wb::animate(card).scaleTo(1.1f).then().scaleTo(1);   // starts at the ';'
health.setValue(health.value() - 17);                // the fill drains, the lag bar follows
```

```wbtheme
@animation pop-in { duration: 0.3; ease: out-back; from { opacity: 0; scale: 0.8 } }
Panel.menu { on-appear: pop-in }
```

The `widgetbox_hud_demo` example is a game HUD: a health bar and a score counter driven by buttons, an icon spun by the builder, a menu that staggers in and a pause panel that fades out, from `examples/hud_demo/hud.wbtheme` (edit it while the demo runs). Its smoke test (`example_hud_demo_smoke`) presses Damage and checks the bar. Desktop only, like the other examples except the hello world.

The `widgetbox_scene_editor` example (`examples/scene_editor`) is a WYSIWYG editor for game screens whose canvas is live WidgetBox widgets. It shows the scene in the built-in dark theme, in a pixel-art skin (textures and effects from `examples/scene_editor/assets/scene_skin.wbtheme`), or both side by side (it starts with both). Panels for the Palette (drag a node onto the canvas), the Hierarchy (F2 renames a node in its row), the Canvas, the Inspector (a property grid), the Skin (the skin's theme source, edited live: a parse error keeps the last good skin and is listed in the Console) and the Console sit in a dock space. It has an edit mode and a play mode (F5), undo and redo, copy and paste, a grid with snapping, and `.wbscene` files. Run it with `build/examples/widgetbox_scene_editor`, or `--tour` for a scripted headless walkthrough that exits 0 when every check passes. Its ctests are `example_scene_editor_smoke` and `example_scene_editor_tour`. Desktop only. Its core (`examples/scene_editor/core`) links `widgetbox::core` alone; only `host/` touches SDL.

Known limits: above a transform scale of 16 the drawing stretches by `s / 16`; rotated text from `wb::text`'s `FontSystem` is resampled (it has no SDF glyphs yet); a clip under rotation clips to its bounding box, and a translucent parent's overlapping children show through each other (layers add exact clipping and group opacity); an open popup follows a moving anchor only at the next layout. Toast, Dialog, Popup and Menu closes do not play exits yet.

### Layers and effects

Any widget subtree can render into an offscreen layer and be composited back with an effect, set from code or a theme file and animated like any style value. The [effects guide](docs/guides/effects.md) covers it all.

- **Built-in effects** (`<widgetbox/effects.hpp>`, `Widget::setEffects`): glow, outline and a drop shadow from the content's shape; tint, desaturate, dissolve and a shine sweep; the mesh deformations wobble, ripple and scale pulse; true group opacity (`isolate`); and a backdrop blur of what lies behind a widget, the host's 3D scene included.
- **Custom shaders**: your own fragment shader against the documented ABI in `<widgetbox/shaders/custom_effect.glsl>`, registered on each renderer (`registerShader`), with 16 animatable parameters and two textures; theme files name them (`shader: crackle 1 0.5`).
- **Theme files and animation**: `glow: $primary 8`, `dissolve: 0 #ff8000`, `backdrop-blur: 12`, and keyframes such as `effect-amount` and `shader-param-1`; the builder has `effectAmount`, `spreadRadius`, `deformAmplitude` and `shaderParam`.
- **The same on both renderers, crisp, reused**: layers are draw data planned by one GPU-free planner and drawn by `wb::sdl3` and `wb::vulkan` with the same shaders (within 1 per channel of each other for layers). Layers are rendered at the pixel size they are shown at, in 16-bit float, and match the plain drawing within 1 where nothing translucent overlaps; a layer is rendered again only when its content changes; no pipeline is created inside a frame; a steady frame allocates nothing. A renderer or frame that cannot draw an effect draws the plain content.

```cpp
card.setEffects(wb::Effects{.spread = wb::SpreadEffect{.color = {120, 200, 255, 255}, .radius = 10}});
wb::animate(card).duration(1.5f).spreadRadius(4, 16).repeat(-1).yoyo();
```

```wbtheme
Panel.glass { backdrop-blur: 12 alpha(black, 20%); radius: 14 }
Button:hover { glow: $primary 10; shine: alpha(white, 60%) 30 24 0.8 }
```

The `widgetbox_effects_gallery` example shows every effect, a backdrop over a moving pattern and a custom shader through `wb::App`, on SDL's renderer or with `--vulkan` on `wb::vulkan`. Its smoke tests (`example_effects_gallery_smoke`, headless, and `example_effects_gallery_vulkan_smoke`, label `gpu`) run 120 frames. The Android smoke apps read back a pixel of a glow's halo on the device.

### Full skinning

<img src="docs/images/skin_gallery.png" alt="The skin gallery: buttons, toggles, sliders, fields and tabs drawn from images" width="640">

Every part of every widget can be drawn from an image, including the parts drawn as shapes: a checkbox's tick, a radio's dot, a slider's track, fill and thumb, a scrollbar's track and thumb, a dropdown's arrow, the focus ring. The [skinning guide](docs/guides/skinning.md) covers it all, with the full catalogue of parts.

- **Skins, marks and ring skins** (`<widgetbox/skin.hpp>`): a part's box takes a nine-slice `skin`, its glyph a `mark`, its focus ring a `focus-ring-skin`; `skin-tint`, `mark-tint`, `skin-fit: reveal` (a fill uncovers its image) and `image-rendering: pixelated` (nearest sampling) cascade on their own. The scroll views have a `track` part.
- **Per state, cross-faded**: a skin per state rule, cross-faded over the state's transition (the old image, then the new one over it).
- **In code**: `Widget::setSkin(part, states, PartSkin)` wins over the theme, per part and per state; `clearSkins()`. `Widget::setStylePatch` does the same for any style field, and wins over both.
- **Animated**: sprite sheets (`frames(image, count, fps, columns, gap, loop | once)`) on the unscaled frame clock, redrawn only when a frame changes; `skin-tint` and `skin-frame` animate like other style values.
- **Named by the host**: `texture("name")` in a theme, or `NineSlice::name` in code, resolved through `Context::setTextureResolver` (inside `update()` only, with hot reload, refresh and diagnostics), so a theme can draw an engine's assets and its `VkImage`s or SDL textures.
- **Crisp, and the same on both renderers**: densities (`image("a.png", 2x)`), `image-set(...)`, SVG rasterised at the window's scale and again when it changes, and a half-texel inset rule that keeps atlas neighbours out of scaled skins without padding. Skins match within 1 per channel between `wb::sdl3` and `wb::vulkan`, art at its own density is texel-exact, a part's effects (`Slider::thumb { glow: ... }`) apply to the part alone, cached layers re-render only when a texture they sample changes, and a steady skinned frame allocates nothing and creates no texture, sampler or pipeline.

```wbtheme
Button { skin: nine-slice(texture("ui/button"), 4); image-rendering: pixelated; transition: 0.15 }
Button:hover { skin: nine-slice(texture("ui/button-hover"), 4) }
Checkbox::indicator:checked { mark: texture("ui/tick") }
Slider::fill { skin: nine-slice(image("fill.png", 2x), 2); skin-fit: reveal }
Button.flame { skin: frames(texture("ui/flame", 0, 0, 8, 8), 8, 10, 4) }
```

```cpp
ctx.setTextureResolver([&](std::string_view name) -> std::optional<wb::TextureRef> {
    if (const Asset* a = assets.find(name)) return wb::TextureRef{.texture = a->id, .textureSize = a->size};
    return std::nullopt;
});
play.setSkin("", wb::WidgetState::Hovered, wb::PartSkin{.skinTint = wb::Color{255, 220, 120, 255}});
```

The `widgetbox_skin_gallery` example skins every game-facing widget from `examples/skin_gallery/skins.wbtheme` (pixel art generated at startup and named through a resolver, an 8-frame flame flipbook, an SVG badge at the window's scale, a code skin) through `wb::App`, on SDL's renderer or with `--vulkan` on `wb::vulkan`. Its smoke tests (`example_skin_gallery_smoke`, headless, and `example_skin_gallery_vulkan_smoke`, label `gpu`) run 120 frames. The Android smoke apps read back a skinned checkbox's tick mark on the device.

### Game navigation and input

WidgetBox is now usable with a gamepad, a D-pad and a touch screen as well as a keyboard and mouse. The [game input guide](docs/guides/game-input.md) covers it all.

- **Gamepad events**: axes (`GamepadAxisEvent`), device add and remove with a type (Xbox, PlayStation, Nintendo, generic), more buttons, repeat flags, and a virtual pad for touch controls. `GamepadButton` names are positions: activate is A (south) and back is B (east) in every family.
- **Input families** (`Context::inputFamily()`): keyboard and mouse, touch, and one per pad type, switched by the last input used; mobile apps start in Touch.
- **Stick and D-pad navigation**: the left stick drives focus with hysteresis and repeat (`setNavRepeat`), with focus neighbours, blocks, focus groups (wrap, stop, memory) and `enterFocus()`.
- **Bindings and tabs**: gamepad buttons on commands and `bindButton`; shoulders switch `TabView` pages.
- **`ScreenStack`**: push and pop screens with a back rule (B, Escape, Back) and fade or slide transitions.
- **`ButtonPrompt`**: the right glyph for the current family (built in, or from `@prompts` in a theme file).
- **Presets and overscan** (`wb::presets::tv()`, `handheld()`, `phone()`): scale, font scale, minimum target size, overscan and `Window::safeRect()`.
- **Touch controls**: `VirtualStick`, `TouchButton` and `TouchControls`. A `TouchButton` can let go when the finger slides off (`Slide::Release`) or hand the press to the button it slides onto (`Slide::Transfer`, a thumb rocking from GAS to BRAKE), and can read the finger's position as an analog value (`setAnalog`) that drives a virtual trigger (`setGamepadAxis`). `VirtualStick::setAxes` locks a stick to one axis (steering).
- **Hit slop**: `Widget::setHitSlop(insets)` lets a pointer find a small button a little outside its bounds; a neighbour's real bounds still win. `Window::widgetAt(point)` asks the same hit test without routing anything.
- **The active pad, rumble and players**: `Context::activeGamepad()` is the pad used last; `rumble(pad, low, high, seconds)` shakes it and is harmless without one. `setGamepadPlayer(pad, player)` numbers the players, and `Widget::setPlayerScope(player)` gives a player's pad its own focus inside a subtree (couch co-op menus) while the window's focus stays put.
- **Remapping**: `Context::captureNextInput` takes the next button, trigger, stick direction, key, mouse button or turn of the wheel before any routing; `BindingButton` shows a binding and captures a new one when activated (`setCaptureOptions`, `setCapturingText`), for the app to apply with `CapturedInput::button()` and `Command::setGamepadButton`. `KeyBindingButton` does the same for keys, mouse buttons and the wheel, with an `InputBinding` that the game matches events with and saves as text. `ButtonPrompt(Shortcut)` shows a key in every family. `gamepadButtonName` and `parseGamepadButton` save and load bindings by name.
- **Allocation-free in a steady frame**: polling, repeats, held focus moves, a dragged stick and prompt painting.

The `widgetbox_game_menu` example (`examples/game_menu`) is a game menu with a screen stack, tabs, prompts and a touch layer, run with a keyboard, a pad or a touch screen. The `widgetbox_game_ui` example rebinds its keys and mouse buttons with `KeyBindingButton`s and its pad buttons with `BindingButton`s on its Controls page, rumbles the pad on each shot, and its Fire and Jump touch buttons transfer a sliding thumb and have hit slop.

### HUD and world UI

WidgetBox can now place UI on 3D points and in the 3D world. The [HUD and world UI guide](docs/guides/hud.md) covers it all; the library knows nothing of your camera or scene, you give it a projection callback and, for world screens, a texture and a ray hit.

- **`WorldAnchorLayer`** (`<widgetbox/hud.hpp>`): `addAnchored<Label>({.position = p, .fadeNear = 20, .fadeFar = 40}, "Goblin")` follows a 3D point through your `WorldProjector`, with pivot, offset, distance fade and scale, and `Offscreen::Edge` indicators (an arrow at the layer's edge, correct for targets behind the camera). Call `reproject()` each frame; moving anchors never relayout.
- **`TransientLayer`**: damage numbers, short texts and icons that rise, pop and fade, from a fixed pool painted from cached glyph runs, in layout or world coordinates.
- **`Minimap`**: a round or rectangular view of a host map texture, rotating with the heading, with markers and a player arrow. **`Compass`**: a heading strip with ticks, labels and markers. `Painter::imagePolygon` draws the clipped map.
- **`WorldScreen`** (`<widgetbox/world_screen.hpp>`): a window the host renders into a texture and draws on a surface in the world. The host feeds ray hits as uv (`pointerMove`, `pointerDown`, `pointerUp`, `scroll`); `enterFocus()` redirects keyboard and gamepad input to it, `needsRender()` skips re-rendering an unchanged screen.
- **Allocation-free in a steady frame**: reprojecting anchors, transient spawns, minimap and compass paint, world-screen pointer input and `contentHash()`. The reference HUD (1280 x 720, 20 anchors, a minimap, a compass and about 100 live numbers) takes 75 us a frame on the CPU in the local benchmark, against a 1 ms budget.

```cpp
layer.setProjector([&](wb::Vec3 p) { return camera.project(p); });   // -> optional<Projection>
auto& name = layer.addAnchored<wb::Label>({.position = enemy.pos, .offscreen = wb::Offscreen::Edge}, "Goblin");
numbers.spawnNumber(enemy.pos, 42);                                  // floats up from the enemy
```

The World tab of the `widgetbox_hud_demo` example shows it all: six targets under an orbiting camera with named anchors and two edge indicators, Space for damage numbers, a minimap, a compass and a terminal `WorldScreen` clicked through uv. `example_hud_demo_smoke` also checks the world (`hud-world-ready`).

### An example game UI

`widgetbox_game_ui` puts animation, effects, skinning, game input and the HUD together (`examples/game_ui`), and adds the two pieces a game needed that the library lacked. The [game UI guide](docs/guides/game-ui.md) explains the choices.

- **The example**: a main menu, a lobby table, settings with scale presets, a loading screen, an in-game HUD over a 3D scene (name plates, edge indicator, minimap, compass, damage numbers, bars, chat, prompts and touch controls), an inventory with drag and drop, and a pause menu whose card floats over the blurred scene. A terminal in the world is a `WorldScreen` rendered to a texture and clicked through a camera ray. The look is one theme file, `examples/game_ui/assets/game_ui.wbtheme` (skins, animations, triggers and effects). On the desktop it reloads when saved: the file that reloads is the one the app loaded, the working directory's `game_ui.wbtheme` if there is one, else the copy beside the executable, which a build refreshes from the source tree's file (the guide's section 7).
- **Run it**: `build/examples/widgetbox_game_ui` (SDL_GPU), `--vulkan` (the same game on `wb::vulkan`, in a build that has `widgetbox::app_vulkan`; otherwise it logs `game-ui no-vulkan` and exits with 77), `--tour` (a scripted walkthrough that logs `game-tour <step>`), `--exit` (stop when the tour ends), `--headless`. It runs on `wb::App`, which draws its scene under the UI. Its core links `widgetbox::core` alone; only `host/` touches SDL, SDL_GPU or Vulkan. It runs on Android (SDL_GPU and Vulkan) and iOS (SDL_GPU; Vulkan on iOS is compile-only), and CI plays the tour on the Android emulator and the iOS simulator.
- **`wb::Crosshair`** (`<widgetbox/crosshair.hpp>`): a centred HUD crosshair with four shapes (`Cross`, `Dot`, `CrossDot`, `Circle`), a spread that eases open like a weapon's bloom, a hit marker, and an outline so it reads on any backdrop. It repaints without relayout and allocates nothing.
- **`wb_add_app(... ASSETS <dir>)`**: the files under `<dir>` are reachable by relative path through `wb::sdl3::readFile` and `App::loadTheme` on every platform: copied next to the executable on the desktop, bundle resources on iOS, APK assets on Android (declared in Gradle's `wbApps`). See [WidgetBox on phones](docs/guides/mobile.md), section 2.

```cmake
wb_add_app(my_game SOURCES main.cpp ASSETS ${CMAKE_CURRENT_SOURCE_DIR}/assets)
```

### Gestures

Recognisers for tap, long press, double tap, pan, swipe, pinch and rotate attach to any widget and compete under fixed rules: the innermost wins, a control keeps its click, a scroll view beats an outer pan along its axis, and a pinch never scrolls. The [gestures guide](docs/guides/gestures.md) has the rules, the platform defaults (`GestureSettings`, from `PlatformBackend::gestureDefaults()`), a haptics hook and how to test with an injected clock.

```cpp
// map is a MapView, the app's own widget type. PinchGesture::scale is cumulative from 1 since
// the pinch began; the last scale is held by value (the recogniser lives as long as map).
auto last = std::make_shared<float>(1.f);
map.addGesture<wb::PinchRecognizer>().pinched.connect([&map, last](const wb::PinchGesture& g) {
    if (g.state == wb::GestureState::Began) *last = 1;
    if (g.state == wb::GestureState::Cancelled || !(g.scale > 0)) return;
    map.zoomBy(g.scale / *last);
    *last = g.scale;
});
```

- **Overscroll**: a `ScrollArea` bounces (iOS) or stretches (Android) past its content's end under a touch pan or a fling, per platform and per theme (`overscroll: platform | none | bounce | stretch`). The mouse wheel never does.
- Positions in recogniser signals are in the frame `handleEvent` receives (window-relative layout units for an untransformed widget).
- Touch double taps are counted per finger, and the game UI example has a look-and-zoom camera built on a pan and a pinch.

### Game UI and rendering at a glance

- [Animation](docs/guides/animation.md): render transforms, tweens, animations as data and triggers in theme files.
- [The Vulkan renderer](docs/guides/vulkan.md): a renderer for engines that own a Vulkan device.
- [Custom drawing](docs/guides/custom-drawing.md): polygons, arcs, gradients and styled text in a widget of your own, with a gauge as the example.
- [Windows](docs/guides/windows.md): fullscreen, size limits, vsync, a frame limit, the loop of a game, keeping the screen on, phone orientation and the system's own file dialogs.
- [Effects](docs/guides/effects.md): glow, blur, shine, dissolve and the layer cache.
- [Skinning](docs/guides/skinning.md): nine-slices, flipbooks and a skin for every part.
- [Game input and navigation](docs/guides/game-input.md): gamepads, input families, focus maps, screens, prompts, presets and touch controls.
- [HUD and world UI](docs/guides/hud.md): anchors, damage numbers, the minimap, the compass and world screens.
- [Building a game UI](docs/guides/game-ui.md): all of it in one example, plus the crosshair and shipped assets.

## Theming

Every widget's look comes from a `wb::Theme`: design tokens plus rules per type, tag, part and state. `wb::themes::dark()` and `wb::themes::light()` are built in, and a theme can be a text file in a CSS-like `.wbtheme` syntax that updates the running app when you save it:

```wbtheme
// themes/brand.wbtheme
@base dark;
@tokens { primary: #E0457B; radius-sm: 8; }
Button.primary { color: $on-primary }
Button:hover { background: mix(white, 8%) }
Panel.frame { border-color: alpha($primary, 50%) }
Label.muted { color: $text-muted }
TextField:focus { border-color: $primary }
```

```cpp
app.loadTheme("themes/brand.wbtheme");  // logs problems, keeps the last good theme, reloads on save
```

`@base dark` regenerates all built-in rules from the tokens, so changing `primary` recolours every widget. One widget's look in code, without a tag and a rule, is `widget.setStylePatch(wb::StylePatch{...})`, which wins over the theme. Code that measures text itself re-measures on `Context::themeChanged` (or in a `Widget::themeChanged()` override), which follows every theme change, reload and new font. Fonts, imports, scoped themes and the image syntax are covered in the [theming guide](docs/guides/theming.md), and skins (images for every widget part, per state, animated, named by the host) in the [skinning guide](docs/guides/skinning.md). The `widgetbox_theme_switcher` example loads its two themes from `examples/theme_switcher/themes/`. There is no hot reload on phones.

## Phones

The same app targets Android (8.0 and later, Vulkan) and iOS (15.0 and later, Metal). Android is verified on an API 33 emulator. iOS is built and run only by CI, on a simulator without a GPU that SDL_GPU Metal accepts: CI runs the iOS apps headless (UIKit window, layout, painting into draw data, suspend and resume, no renderer), and Metal rendering on iOS is not verified by CI; the manual checklist (docs/guides/mobile.md, section 10) has not been run yet. Requirements:

- **Android:** an Android SDK with NDK r30 (`30.0.16248370`), platform `android-36`, JDK 17, Ninja, CMake 3.28+ on `PATH`, and CMake 3.30+ as `cmake.dir`. Add WidgetBox as source (`add_subdirectory` or FetchContent), not with `find_package`.
- **iOS:** macOS with Xcode and CMake 3.30+.

Include `<widgetbox/main.hpp>` in the file that defines `main` (it makes `main` SDL's entry point on phones and supplies `WinMain` on Windows), and build the app with `wb_add_app` instead of `add_executable`:

```cpp
#include <widgetbox/app.hpp>
#include <widgetbox/main.hpp>

int main(int, char**) {
    wb::App app{"My App"};
    // ...
    return app.run();
}
```

```cmake
wb_add_app(my_app SOURCES main.cpp BUNDLE_ID com.example.myapp)
```

On Windows the app is a GUI-subsystem executable (no console window; `CONSOLE` opts out). `BUNDLE_ID` is the app's store identity: without it, debug builds use `org.widgetbox.<name>` with a warning, and signing and the store targets fail. See [packaging](docs/guides/packaging.md).

Build the hello world for Android (with `sdk.dir` and `cmake.dir` in `platform/android/local.properties`; the APK lands in `platform/android/app/build/outputs/apk/debug/`):

```sh
platform/android/gradlew -p platform/android assembleDebug \
  -Pwb.app=widgetbox_hello_world -Pwb.cmakeVersion=4.4.4   # the version of the CMake in cmake.dir
```

And for the iOS simulator:

```sh
cmake -S . -B build-ios -G Xcode -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphonesimulator -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0 -DWIDGETBOX_BUILD_TESTS=OFF -DWIDGETBOX_INSTALL=OFF
cmake --build build-ios --config Debug --target widgetbox_hello_world -- -sdk iphonesimulator
```

See [WidgetBox on phones](docs/guides/mobile.md) for the Gradle and Xcode projects, the app lifecycle (save state on `Lifecycle::DidEnterBackground`), GPU device loss, safe areas, Back, the on-screen keyboard, docking on phones and the device smoke tests.

## Long press and touch selection

A touch long press opens the context menu of the widget under the finger, or hands the finger to a widget that overrides `Widget::acceptsTouchHold`/`touchHeld`. On `TextField`, `TextEdit` and `CodeEditor` it selects the word under the finger, with drag handles (teardrop on Android and desktop, lollipop on iOS, from `GestureSettings::selectionHandles`) and an edit bar of Cut, Copy, Paste, Select All and More.
`SelectionHandle` and `EditBar` are themeable types; `PlatformBackend::hasClipboardText()` lets the bar check Paste without reading the clipboard.
See [Gestures, section 9](docs/guides/gestures.md#9-long-press-context-menus-and-text) and [WidgetBox on phones, section 14](docs/guides/mobile.md#14-touch-selection).

## Keyboard, safe areas and system settings

On Android and iOS the on-screen keyboard no longer covers the field being typed in: `Window::keyboardRect()` is reported by the new `widgetbox::native` module, and the Context scrolls the nearest `ScrollArea`, then lifts the content (`Window::keyboardLift()`), to keep the caret above it. `Widget::setSafeAreaBleed` lets one widget's background reach under the notch and the bars (`Widget::backgroundRect()`) while its content stays inside. The Context follows the system text size (`TextScaleSettings`, on by default on phones), reduced motion (`Context::reducedMotion()`: non-essential animations, state transitions and overscroll stand down; `Animator::StartOptions::essential` opts out) and the dark or light appearance (`App::followSystemAppearance`, `Context::setTheme(theme, seconds)` for the blend).
See [WidgetBox on phones, sections 5, 7, 16 and 17](docs/guides/mobile.md#16-system-settings) and [Theming, section 4](docs/guides/theming.md#4-focus-ring-fonts-and-transitions).

## Haptics, idle, memory and phone files

- Real haptics on Android, iOS and macOS (`native::Platform::haptics()`, installed by `wb::App` wherever the native module is built; it does nothing on other platforms), with a tick for each caret stop a touch selection handle moves over.
- A still window draws no frames (`needsRedraw()` false, no timer); a test holds every built-in widget to it, and the exceptions are documented.
- `Context::trimMemory()` frees text layouts, unused glyph pages, reloadable image copies (`setTextureReloader`) and renderer layer textures; `wb::App` runs it on `LowMemory`.
- Android activity re-creation (an overlay, a display-size change) keeps the app, its `Context` and its widgets running.
- System file pickers on Android (Open, OpenMultiple, Save, with `content://` paths) and iOS (also SelectFolder), plus `sdl3::writeFile` and the app's own storage in `FileSystem::places()`.

See [WidgetBox on phones, sections 3, 18 and 19](docs/guides/mobile.md#18-haptics-idle-pacing-and-memory).

## Screen readers

Every widget describes itself to TalkBack (Android), VoiceOver (iOS and macOS), UI Automation screen readers such as Narrator and NVDA (Windows) and Orca (Linux, AT-SPI), which `wb::App` wires through the native module at no cost while no screen reader is on; custom widgets override `describeAccessibility`, and `WIDGETBOX_APP_A11Y_CHECK=1` lists nameless controls. A control can take its name from the `Label` beside it (`setLabeledBy`), and `setAccessibleHeading` makes a title a heading that readers can jump to. See [Accessibility](docs/guides/accessibility.md).

## Testing your UI

`wb::TestDriver` (`<widgetbox/test_driver.hpp>`, in `widgetbox::core`) works a window in your own tests as a user does: it finds things by the name a screen reader uses, clicks, drags, types, taps and presses gamepad buttons, and says what was in the way when it can't. It needs no window on a screen, no GPU and no particular test framework. See [Testing your UI](docs/guides/testing.md).

## Languages

WidgetBox's own texts (dialogs, the file dialog, menus, the find bar, the property grid, key names, what screen readers say) are English until an app translates them: `wb::parseStrings` reads a strings file and `Context::setStrings` puts it in place, also while the app runs, with plural forms by Unicode's CLDR rules. `Context::setRegion` sets the decimal and group separators, the first day of the week and the date format. The library ships no translations; `docs/strings-template.strings` has every text with a note for the translator, and the editor shell's View > Language shows a complete French one. Text in Hebrew and Arabic reads in the right order, and `Context::setLayoutDirection` mirrors the whole layout for them, also while the app runs (the dashboard and the editor shell have a switch to try it). The guide also says which scripts need a font of their own, and how to add one. See [Languages](docs/guides/languages.md).

## Packaging

`wb_add_app` takes `ICON` (one PNG or SVG, turned into the Android adaptive icon, the iOS app icon set and the desktop window icon and Windows resource), `BUILD_NUMBER`, `ORIENTATIONS`, `PERMISSIONS`, `ANDROID_SOFT_INPUT`, `ANDROID_CONFIG_CHANGES`, the Android signing key and the iOS team and profile. A desktop configure of a source build generates each app's Android Gradle project and the targets `<app>_apk_debug`, `<app>_apk` and `<app>_aab`; the Xcode generator adds `<app>_xcarchive` and `<app>_ipa`. A nightly workflow builds the store packages (signed with a throwaway key, for inspection only). See [Packaging an app](docs/guides/packaging.md).

## Examples and guides

The hello world and the game UI have icons and are packaged by the nightly store jobs; the editor shell has an icon and is desktop-only through `wb_add_app`'s `DESKTOP_ONLY` (an Android or iOS build of it is an error). The guides: [layout](docs/guides/layout.md), [phones](docs/guides/mobile.md), [gestures](docs/guides/gestures.md), [accessibility](docs/guides/accessibility.md), [testing your UI](docs/guides/testing.md), [languages](docs/guides/languages.md), [theming](docs/guides/theming.md) and [packaging](docs/guides/packaging.md).

## SDL3 backend

`widgetbox::sdl3` has an SDL_GPU renderer and an SDL3 platform. The renderer targets Vulkan, Metal and Direct3D 12; so far only Vulkan has been run. It is built by default (`WIDGETBOX_BACKEND_SDL3`) and links SDL3 publicly, because `widgetbox/sdl3.hpp` includes `<SDL3/SDL.h>`. `widgetbox/app.hpp` includes no SDL header.

**Owning mode** (`sdl3::Renderer::createOwning`, used by `wb::App`): the renderer creates the SDL_GPUDevice and owns the whole frame. You claim each SDL window with `claimWindow`, and `Context::render` acquires the swapchain textures, clears them, records the frame and submits. Presentation is SDR with VSYNC through a non-sRGB swapchain.

**Borrowing mode** (`sdl3::Renderer::createBorrowing(device)`): the host owns the device, the command buffer and the frame. Per frame the host calls `Context::update`, then `Context::prepareFrame` (which paints and creates every texture the frame needs before the command buffer exists), then acquires `cmd` and records its own passes, then calls `beginFrame(cmd)`, `setTarget` for each window and `Context::render`, which records into `cmd` and never submits; the host submits. See [Embedding WidgetBox in an SDL3 host](docs/guides/embedding-sdl3.md) and the `widgetbox_embedded` example, which also shows an external (host-rendered) texture and a detached window on the host's device.

**Alpha and colour:** vertex colours and RGBA8 texture data are straight (non-premultiplied) alpha and sRGB-encoded, as in CSS. The backend premultiplies RGBA8 on upload and blends with `ONE, ONE_MINUS_SRC_ALPHA`, which is source-over in sRGB-encoded space. R8 textures are coverage or SDF distance. A borrowed target with an `_SRGB` format is supported, but it blends in linear space: opaque colours match, translucent ones do not (50 % white over black reads 188, not 128). A float target (`R16G16B16A16_FLOAT`, say) gets linear light, with white at `RenderTarget::sdrWhiteScale`.

**Clipboard:** `PlatformBackend::hasClipboardText()` (default `!clipboardText().empty()`) answers whether there is text to paste without copying it; the SDL3 platform uses `SDL_HasClipboardText`.

**Threading:** the UI is single-threaded. Only `Context::post` may be called from other threads. It queues the job and calls the wake hook, which pushes one coalesced SDL event, so a blocked loop wakes within milliseconds. From a worker thread, stop the app with `app.context().post([&] { app.quit(); })`.

**Shaders:** the shader sources and their compiled bytecode live in `src/shaders/`, shared by the SDL3 and Vulkan renderers; the bytecode is committed in `src/shaders/compiled/`, so builds never need shader tools. Maintainers regenerate it with `cmake -P tools/compile_shaders.cmake` (add `-DCHECK=ON` to verify the committed files). The tools are pinned: glslang 16.6.0 (tag `vulkan-sdk-1.4.363.0`), SPIRV-Cross (the same tag) and DXC v1.9.2609. It runs on Linux x86_64 and Windows x64.

## Vulkan renderer

`widgetbox::vulkan` (`<widgetbox/vulkan.hpp>`, namespace `wb::vulkan`) is a second renderer for engines that already have a Vulkan device. It draws the same draw data with the same SPIR-V and the same draw planner as the SDL3 renderer, and matches it within 1 per channel. It is built by default (`WIDGETBOX_BACKEND_VULKAN`) and needs only the Vulkan headers: WidgetBox never links or loads the Vulkan loader. The host passes `vkGetInstanceProcAddr`. The headers come from `WIDGETBOX_VULKAN_HEADERS_TARGET`, an existing `Vulkan::Headers`, the VulkanHeaders or Vulkan packages, or the pinned Vulkan-Headers `vulkan-sdk-1.4.363.0` tarball.

- **Embedded:** WidgetBox records into the engine's command buffers and render passes and never submits. Per frame: `ctx.render()` and `takeFrame()` on the UI thread; `prepare(frame, cmd, slot)` outside any render pass (texture uploads), then `draw(frame, window, cmd, target)` inside the engine's pass (a `VkRenderPass` subpass or dynamic rendering), on the render thread. Frames are immutable snapshots, so the UI and render threads can differ.
- **Render to image and external images:** `renderToImage` draws a window into an image the engine owns (an in-world screen), and `registerExternal` shows an engine image in a widget.
- **Standalone:** `Device` makes an instance and device, and a `Presenter` owns a swapchain, with the Android surface lifecycle (`surfaceLost`, `setSurface`, `Status::SurfaceLost`).
- **`wb::App` on Vulkan:** the library `widgetbox::app_vulkan` (`<widgetbox/app_vulkan.hpp>`), built when the SDL3 and Vulkan backends both are. `AppOptions::renderer = wb::vulkan::appRenderer()` runs the App on this renderer, with SDL loading the Vulkan loader. Without a usable device the App's constructor throws `wb::vulkan::Unavailable`, and the app can start again on SDL's renderer.
- **Device loss:** `setDeviceLost`, then `recreate` on a new device, with every texture re-created by `ctx.resume()`.
- Targets in UNORM, sRGB and float formats (scRGB HDR with a paper-white scale). Pipelines are built only when a target is declared, never mid-frame, and a steady-state frame allocates nothing.

The `widgetbox_vulkan_embedded` example is a host with its own SDL window, swapchain, `VkRenderPass` (the Vulkan 1.1 path) and command buffers. It shows a host-rendered scene image and a render-to-image "terminal" window in its UI. Its smoke test (`example_vulkan_embedded_smoke`, label `gpu`) draws 60 frames offscreen, with validation where the layer is installed, and is skipped without a Vulkan device. Desktop only. The SDL3 renderer stays the default for `wb::App` and the tested iOS path; `widgetbox::vulkan` compiles for iOS, for hosts that pick MoltenVK. See [The Vulkan renderer](docs/guides/vulkan.md).

## Text

`widgetbox::core` has no dependencies and ships only a monospace test font. Real text lives in the separate `widgetbox::text` target: HarfBuzz shapes it, FreeType rasterizes it, and the Inter font is embedded. It is opt-in: link it and install it on your `Context`. `wb::App` calls `install` automatically when `widgetbox::text` is built.

```cmake
target_link_libraries(app PRIVATE widgetbox::text)
```

```cpp
#include <widgetbox/text.hpp>

wb::Context ctx;
wb::text::install(ctx);  // every widget's text now renders in Inter
```

Text is styled by the theme: `font-weight` and `font-style` pick a face (or synthesise bold and italic), `line-height` and `letter-spacing` space it, and `text-outline` and `text-shadow` keep it readable over a game scene, without effect layers. A `Label` can mix styles, button prompts and images from markup, and stop after a number of lines:

```wbtheme
Counter.ammo { font-weight: bold; text-outline: 1.5 #000000C0; text-shadow: 0 2 3 #00000080 }
```

```cpp
hint.setRichText(wb::RichText::parse("Press [prompt=A|E] to [b]open[/b] the gate"));  // E on a keyboard
blurb.setWrap(true).setMaxLines(2);  // ends with an ellipsis
```

Colour glyphs (emoji) work from any font added to a family: COLR version 0 and 1, sbix and CBDT, not `SVG `. They keep their colours whatever the text's colour is. WidgetBox ships no emoji font; one call adds the system's, and fallback fonts serve every family:

```cpp
wb::text::FontSystem& fonts = *wb::text::installed(app.context());  // wb::App installed it
if (!wb::text::addSystemEmoji(fonts)) fonts.addFallbackFontFile("assets/MyEmoji.ttf");  // some systems have none to read
fonts.addFallbackFontFile("assets/NotoSansJP-Regular.ttf");  // mapped, not copied
```

Text is ordered, broken into lines and split into characters by Unicode's rules (UAX #9, #14 and #29): Hebrew and Arabic with numbers and English names in them read in the right order, and Chinese and Japanese lines break between characters. Korean words can be kept whole (`Context::setKeepKoreanWords`), and `wb::keepLeftToRight` keeps a sum or a phone number in order inside Arabic or Hebrew text. Thai, Lao, Khmer and Burmese lines break at words once the app gives a dictionary (`Context::setWordBreaker`). Inter has the Latin, Greek and Cyrillic letters; other scripts need a font. See [Languages](docs/guides/languages.md), section 8.

The properties, the markup and which widgets draw decorations are in the [theming guide](docs/guides/theming.md), section 4.

Options:

- `WIDGETBOX_TEXT` (default ON): build `widgetbox::text`. With `-DWIDGETBOX_TEXT=OFF` FreeType and HarfBuzz are never downloaded, but `WIDGETBOX_BACKEND_SDL3` (ON by default) still resolves SDL3, which may download about 15.7 MB. A core-only configure that downloads nothing needs `-DWIDGETBOX_TEXT=OFF -DWIDGETBOX_BACKEND_SDL3=OFF`, plus `-DWIDGETBOX_BUILD_TESTS=OFF` when fully offline (the tests download files of their own, see below).
- `WIDGETBOX_FREETYPE_TARGET`, `WIDGETBOX_HARFBUZZ_TARGET` (default empty): link this existing target instead of fetching the library. When they are empty, a target the consumer already defined before `add_subdirectory(WidgetBox)` is reused (`freetype` or `Freetype::Freetype`; `harfbuzz::harfbuzz` or `harfbuzz`), so an engine that already builds FreeType or HarfBuzz gets no second copy. Only what is still missing is fetched. If your HarfBuzz target links FreeType, also set `WIDGETBOX_FREETYPE_TARGET` to that FreeType. COLR colour glyphs also need HarfBuzz's raster library, 14.5 or later, as a target `harfbuzz-raster` or `harfbuzz::harfbuzz-raster`: without it they are not drawn.
- `WIDGETBOX_BACKEND_SDL3` (default ON): build `widgetbox::sdl3`. SDL3 is resolved in this order: `WIDGETBOX_SDL3_TARGET`, an existing `SDL3::SDL3` target, `find_package(SDL3 3.2.0 CONFIG)`, then the pinned 3.4.22 tarball built static.
- `WIDGETBOX_SDL3_TARGET` (default empty): link this existing target instead of finding or fetching SDL3.
- `WIDGETBOX_USE_SYSTEM_DEPS` (default OFF): use installed FreeType, HarfBuzz (with `harfbuzz-raster` from pkg-config, when there is one, for COLR colour glyphs) and SDL3 instead of fetching pinned versions.

### Downloads and offline builds

Unless a target variable, an existing target or `WIDGETBOX_USE_SYSTEM_DEPS` supplies them, FetchContent downloads the pinned release tarballs, checked by SHA256: FreeType 2.14.3 (about 2.7 MB) and HarfBuzz 14.6.0 (about 20 MB), and, with the SDL3 backend, SDL3 3.4.22 (about 15.7 MB). Inter is vendored in `third_party/inter/`, and the image decoders stb_image and nanosvg in `third_party/stb/` and `third_party/nanosvg/`, so they are never downloaded. The tests also fetch doctest and, from unicode.org, four of Unicode's test files (`BidiTest.txt`, `BidiCharacterTest.txt`, `LineBreakTest.txt` and `GraphemeBreakTest.txt`), and with `widgetbox::text` two test fonts, Noto Sans Hebrew and Noto Naskh Arabic.

To configure offline, point FetchContent at local copies of the extracted sources:

```sh
cmake -S . -B build \
  -DFETCHCONTENT_SOURCE_DIR_WIDGETBOX_FREETYPE=/path/to/freetype-2.14.3 \
  -DFETCHCONTENT_SOURCE_DIR_WIDGETBOX_HARFBUZZ_SRC=/path/to/harfbuzz-14.6.0 \
  -DFETCHCONTENT_SOURCE_DIR_WIDGETBOX_SDL3=/path/to/SDL3-3.4.22
```

Or use `WIDGETBOX_USE_SYSTEM_DEPS`, the target variables above, or, for core only, `-DWIDGETBOX_TEXT=OFF -DWIDGETBOX_BACKEND_SDL3=OFF` (and `-DWIDGETBOX_BUILD_TESTS=OFF` to skip what the tests download: doctest and Unicode's test files).

### Redistribution

A binary that links `widgetbox::text` contains the Inter font, so it must ship the SIL Open Font License text (`third_party/inter/OFL.txt`) with it, for example in its notices or about box. FreeType's license requires the credit line below in your documentation.

## Installing and find_package

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
cmake --install build --prefix /path/to/prefix
```

Then, in your project (with `/path/to/prefix` in `CMAKE_PREFIX_PATH`):

```cmake
find_package(WidgetBox CONFIG REQUIRED COMPONENTS sdl3)
target_link_libraries(app PRIVATE widgetbox::sdl3)
```

- Components: `core` (`widgetbox::core`), `text` (`widgetbox::text`), `sdl3` (`widgetbox::sdl3`, which links `text` when it was built), `code` (`widgetbox::code`, the optional code-editing module, which links `text` when it was built, for its embedded font, and `Threads::Threads` when it was built with the LSP client), `vulkan` (`widgetbox::vulkan`, which needs the consumer's Vulkan headers: the package finds `VulkanHeaders`, else FindVulkan's `Vulkan::Headers`, and fails the component without them; it never needs the loader) and `app_vulkan` (`widgetbox::app_vulkan`, `wb::App` on Vulkan, which links `sdl3` and `vulkan` and is installed when both are). The editor kit (menus, toolbars, dialogs, data views, docking, editing widgets and file dialogs) is in `widgetbox::core`. The optional code-editing module is the separate `widgetbox::code`. No `COMPONENTS` means every installed one. Requesting one that is not installed fails with `WidgetBox component '<name>' is not installed`. The targets and namespace are the same as with `add_subdirectory`.
- WidgetBox libraries are always static, also with `BUILD_SHARED_LIBS` ON.
- A fetched FreeType and HarfBuzz are installed as internal archives in `lib/widgetbox/` (`widgetbox::wb_freetype`, `widgetbox::wb_harfbuzz`), with no headers, so they never overwrite a system `libfreetype`. They are a full FreeType and HarfBuzz, so do not also link another FreeType or HarfBuzz into the same binary: build WidgetBox with `WIDGETBOX_USE_SYSTEM_DEPS` (or the target variables) instead. A fetched SDL3 is installed into the same prefix by SDL's own rules and found from there. With `WIDGETBOX_USE_SYSTEM_DEPS`, the package finds the system FreeType, HarfBuzz and SDL3 again. A system SDL3 is exported as the variant `SDL3::SDL3` resolved to when WidgetBox was built (`SDL3::SDL3-shared` when the system package has a shared library), so the consumer links that variant, and its SDL3 must provide it.
- A component whose dependency is a plain target your project defined before `add_subdirectory(WidgetBox)` cannot be exported. It is not installed, and configure prints `WidgetBox: not installing <component>: <reason>`.
- `WIDGETBOX_INSTALL=OFF` generates no install rules. That is the default when WidgetBox is not the top-level project.
- License files go to `share/doc/WidgetBox/`: `LICENSE` (WidgetBox), `OFL.txt` (Inter), `JetBrainsMono-OFL.txt` (JetBrains Mono, with `widgetbox::code` and text), `nanosvg-LICENSE.txt` (nanosvg), `Unicode-LICENSE.txt` (Unicode's data), and, with fetched text libraries, `HarfBuzz-COPYING`, `FreeType-LICENSE.TXT` and `FreeType-FTL.TXT`. A fetched SDL3 installs its own license to `share/licenses/SDL3/`.

## Versions

Some lists may get new values in a 1.x release, always at the end: the enums `Key`, `MouseButton`, `GamepadButton`, `AccessRole`, `AccessAction`, `EditAction` and `PlatformBackend::Cursor`, and the kinds of `CapturedInput::input` and `InputBinding::input`. That doesn't count as a breaking change. So give a `switch` over one of them a `default`, and a `std::visit` a branch for the rest. `StringId`, the library's own texts, may get new values too, and its numbers may change: save the key that `Strings::key` gives, not the number. `TextInputOptions` may get new fields at its end.

## Compiler minimums (C++26 mode)

- GCC 15
- Clang 20
- MSVC 19.44
- Apple Clang 17
- Android NDK r30 (Clang 21)

CI builds and tests GCC 15 and Clang 20 at these minimums, and GCC 16.2 and Clang 23 as current compilers. MSVC and Apple Clang are tested at the runner images' versions (Visual Studio 2026 and Xcode 26.6), not at the minimums listed here. CI builds with Android NDK r30 and runs the Android emulator smoke tests (also verified locally on an API 33 emulator). The CI iOS job is meant to build the iOS apps with the runner's Xcode and run them on the iOS simulator; it runs only in CI, and runs the apps headless (no renderer), because the runner's simulator has no GPU that SDL_GPU Metal accepts. Metal rendering on iOS is not verified by CI; the manual checklist (docs/guides/mobile.md, section 10) has not been run yet. Each job and what it proves, how to reproduce one locally, and how to read the status of `main`'s latest run (`cmake -DWAIT=ON -P tools/ci/main_status.cmake`) are in the repository's docs/guides/ci.md.

## Third-party notices

- Inter 4.1 (embedded font, vendored in `third_party/inter/`): SIL Open Font License 1.1, see `third_party/inter/OFL.txt`.
- JetBrains Mono 2.304 Regular (embedded by `widgetbox::code`, vendored in `third_party/jetbrains-mono/`): SIL Open Font License 1.1, see `third_party/jetbrains-mono/OFL.txt`.
- Noto Sans Hebrew, Arabic and JP (the Hebrew font whole, parts of the other two; only in the dashboard example, `examples/dashboard/fonts/`): SIL Open Font License 1.1, see the README there.
- HarfBuzz 14.6.0: MIT license, see `third_party/harfbuzz/COPYING`.
- SDL3 3.4.22: zlib license.
- stb_image 2.30: public domain (or MIT), `third_party/stb/stb_image.h`. WidgetBox uses it under the public-domain alternative.
- nanosvg: zlib licence, see `third_party/nanosvg/LICENSE.txt`.
- Unicode Character Database 17.0.0 (compiled into `widgetbox::core` as tables, for direction, line breaking and characters): Unicode License v3, see `third_party/unicode/LICENSE.txt`. A program that links WidgetBox contains this data, so it must ship that text with it, for example in its notices.
- FreeType: Portions of this software are copyright © 2026 The FreeType Project (https://freetype.org). All rights reserved.

## License

MIT. See `LICENSE`.
