# WidgetBox

**MADE WITH CLAUDE**

WidgetBox is a professional, open-source C++ GUI library that works with any graphics backend and has the same look and feel on every platform. It is a retained-mode widget tree with lambda callbacks, designed for engine editors, in-game UI and standalone cross-platform apps. It draws its own widgets instead of using OS-native controls.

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

`WIDGETBOX_APP_HEADLESS=1` runs the window and the loop with no GPU renderer (nothing is presented), which is enough to check that an app starts.

```cmake
target_link_libraries(app PRIVATE widgetbox::sdl3)
```

Five runnable examples are built with `WIDGETBOX_BUILD_EXAMPLES`: `build/examples/widgetbox_hello_world` (a card, a counter, a second window), `build/examples/widgetbox_theme_switcher` (dark and light themes, UI zoom and a scoped theme), `build/examples/widgetbox_editor_shell` (the Layer 2a editor chrome: a menu bar, a context menu, a toolbar, splitters, a confirmation dialog, toasts and undo, at the editor density; later layers add docking, the property grid and TextEdits) and `build/examples/widgetbox_embedded` (a host that owns its window, device and loop and embeds WidgetBox with the borrowing renderer). A fifth, `widgetbox_game_ui` (the game UI example), is mobile-ready like `widgetbox_hello_world` (icons, Android and iOS packages); `widgetbox_editor_shell` has an icon and is desktop-only (`DESKTOP_ONLY`). Each has a smoke test (`ctest -R example_`): the first three of those are headless, and the embedded one draws real frames on a GPU device (label `gpu`, skipped without one).

## Widgets

Layer 1 has Label, Button, Checkbox, Radio, Slider, ProgressBar, TextField, Dropdown, ScrollArea, Image, Panel (`panel.setTag("frame")` makes it a frame: a border and no fill), Spacer and Separator, and tooltips on any widget through `Widget::setTooltip` (not a widget of their own: the window shows them in its overlay). `<widgetbox/widgetbox.hpp>` includes them all. Every widget is themeable per type, tag, part and state (see `wb::Theme`). The interactive ones take the mouse, touch, pen and keyboard, and gamepad focus navigation reaches them.

**Checkbox** (and **Radio**, whose siblings under one parent form a group):

```cpp
auto& box = root.add<wb::Checkbox>("Show grid", true);
box.onToggle([](bool on) { std::printf("grid %s\n", on ? "on" : "off"); });
box.setChecked(false);  // emits nothing
```

**Slider** (min, max, value; arrow keys and the D-pad step it):

```cpp
auto& volume = root.add<wb::Slider>(0.0f, 100.0f, 50.0f);
volume.setStep(5);
volume.onChange([](float v) { std::printf("volume %.0f\n", static_cast<double>(v)); });
```

**TextField** (single line, with selection, clipboard, undo and inline IME composition; on a phone, focusing it shows the on-screen keyboard):

```cpp
auto& name = root.add<wb::TextField>();
name.setPlaceholder("Your name");
name.onChange([](const std::string& s) { /* every edit */ }).onSubmit([](const std::string& s) { /* Enter */ });
```

**Dropdown** (select-only; the list opens in a popup):

```cpp
auto& size = root.add<wb::Dropdown>(std::vector<std::string>{"Small", "Medium", "Large"});
size.setSelected(1);
size.onChange([&](int i) { std::printf("%s\n", size.items()[i].c_str()); });
```

**ScrollArea** (a vertical column by default; the wheel, touch drags (with a kinetic fling when released fast), the scrollbars and PageUp/PageDown scroll it, and keyboard focus scrolls into view; one with nothing focusable inside becomes a Tab stop whose arrow keys scroll it, see Layer 2b-1 below):

```cpp
auto& list = root.add<wb::ScrollArea>();
list.layout().stretch = 1;
for (int i = 0; i < 100; ++i) list.add<wb::Label>("Row " + std::to_string(i));
```

### Popups and tooltips

Popups, the Dropdown's list and tooltips live in each window's overlay (`Window::overlay()`), above the root. A `wb::Popup` opens next to an anchor (`popup.open(anchor, wb::Placement::Below)`), flips to the other side when it does not fit, and closes on `close()`, a press outside, Escape, Back or gamepad B. A tooltip is one call: `button.setTooltip("Saves the file")` shows it after the pointer rests on the widget. Popups and tooltips stay inside their window: they are clamped into it and never become OS windows of their own, so a popup near the edge of a small window is shortened or moved rather than drawn outside it.

### Layer 2a: editor chrome and services

Layer 2a adds the pieces an editor's frame needs. Every one of them lives in `widgetbox::core` (headers in `include/widgetbox/`, no new CMake target): core's input and focus routing calls into menus and the modal stack, so they cannot sit in a library above it. The `widgetbox::editor` target named in the design is retired: docking (Layer 2c-1) and the editing widgets and file dialogs (Layer 2d-1) went into core too, so the whole editor kit is in `widgetbox::core`.

Services (2a-1):

- **Commands** (`<widgetbox/command.hpp>`): `ctx.commands().add("file.save", "&Save", wb::Shortcut::parse("Primary+S"))` makes a `Command` with a label, a shortcut, enabled, checked and radio-group state and an icon, which menus, toolbars and key bindings share. `Primary` is Ctrl, or Cmd on Apple. Shortcuts and raw `bindKey` bindings are scoped to the application, a window or a widget subtree.
- **Undo** (`<widgetbox/undo.hpp>`): `UndoStack` with merging, macros, a limit and a clean state; `bindUndoCommands(stack, undo, redo)` keeps two commands' enabled state and labels ("Undo New document") in step with it.
- **Editor density**: `themes::editorDark()` and `themes::editorLight()` (smaller type, radii and padding; the density tokens are in the [theming guide](docs/guides/theming.md)).
- **Layout and text performance**: a change re-measures only the changed widget's ancestors (`measureCached`/`arrangeCached`), and painting the same labels again reuses their shaped text (`TextCache`). `Widget::insert` and `moveTo` reparent widgets.

Widgets (2a-2):

- **Menu** and **MenuBar** (`<widgetbox/menu.hpp>`): menus of command items, plain actions, submenus, checkable and radio items and separators, with shortcuts shown, `&` mnemonics and full keyboard navigation. The bar opens its menus by click, F10 or Alt plus a title's mnemonic, and switches menus by hover or Left/Right. The mnemonics fire while a TextField has focus (the field does not consume Alt+A, C, V, X, Z or Space, nor other Alt letters), and are off in Apple modifier mode (`Context::appleModifiers()`, Cmd as Primary). On some platforms the letter may also arrive as typed text in the field: that is unchecked for SDL3 on Linux, pending a hardware check (see "From Layer 2a" in the [follow-up notes](docs/superpowers/notes/2026-10-21-layer1a-followups.md)); while a menu has focus Alt plus a mnemonic does not switch bar menus (Left and Right do). A context menu is `widget.setContextMenu(&menu)`: it opens on the right-button press, or the Menu key or Shift+F10 on the focused widget (with nothing focused those two keys do nothing), and its `aboutToOpen` target is the clicked (or focused) widget.
- **Toolbar** and **ToolButton** (`<widgetbox/toolbar.hpp>`): buttons bound to commands (icon, text or both; the tooltip shows the shortcut), one Tab stop with arrow-key roving, wrapped when it runs out of room, or (Layer 2c-1) with an overflow chevron at its end whose menu lists the tool buttons that do not fit.
- **Splitter** (`<widgetbox/splitter.hpp>`): horizontal or vertical panes with draggable handles, minimum sizes and stretch-weighted resizing; it remembers the desired proportions, so shrinking the window below the minimums and growing it back restores them. Keyboard resizing came with docking (Layer 2c-1).
- **Dialog** (`<widgetbox/dialog.hpp>`): a modal card over a scrim in the window's overlay, with a default button, Escape to reject, a focus trap and a `finished(result)` signal; `showMessage(window, title, text, buttons, done)` builds one in a call. While a modal is open, application- and window-scoped key bindings (with them F10 and the menu bar's Alt mnemonics) do not fire; widget-scoped bindings inside the dialog do. Enter in a TextField inside a dialog submits the field only (the field consumes it); with focus on the dialog itself Enter clicks the default button, and a focused button, checkbox, radio, dropdown or tool button activates as usual.
- **Toasts** (`<widgetbox/toast.hpp>`): `notify(window, "Saved", {.kind = wb::ToastKind::Success})` stacks a timed notification at the bottom right, paused while hovered, with an optional action button. Toasts stay clickable above an open dialog but never take focus. A press on a toast while a menu is open closes the menu and is consumed, as a press anywhere outside the menu is.

```cpp
wb::Command& save = ctx.commands().add("file.save", "&Save", wb::Shortcut::parse("Primary+S"));
save.onTriggered([&] { wb::notify(win, "Saved", {.kind = wb::ToastKind::Success}); });
auto& bar = win.root().add<wb::Column>().add<wb::MenuBar>();
bar.addMenu("&File").addCommand(save);
```

### Layer 2b-1: virtualized views

Layer 2b-1 adds the data views' virtualization core with a list and a tree that stay smooth at 100 000 rows. Like 2a, it all lives in `widgetbox::core`. The table, the thumbnail grid and drag and drop came in Layer 2b-2 (below).

- **Models** (`<widgetbox/item_model.hpp>`): abstract `ListModel` and `TreeModel` classes that a host derives from. They are held by `std::shared_ptr`, so a view keeps its model alive and several views can share one. They emit incremental change signals (rows inserted, removed or changed, and reset). Two models are ready-made: `StringListModel`, and `TreeStore` (stable ids). An `ItemKey` names a row: the row index in a list (it shifts on insert and remove), the model's id in a tree. `ItemSelection` (`<widgetbox/item_selection.hpp>`) stores keys as ranges, so selecting 100 000 rows is cheap.
- **ListView** and **TreeView** (`<widgetbox/list_view.hpp>`, `<widgetbox/tree_view.hpp>`, on `ItemView` in `<widgetbox/item_view.hpp>`):
  - **Rows.** Only the visible rows, plus a small overscan, exist as pooled `ViewItem` widgets, and scrolling rebinds them to other rows. An `ItemDelegate` (`create` once per pooled item, `bind` per row) gives rows any content. All rows have one height (`setRowHeight`, or derived from the row style).
  - **Selection.** `SelectionMode::NoSelection`, `Single` (default) or `Multi`, with click, Shift-click and Primary-click.
  - **Keyboard.** Up/Down, Home/End and PageUp/PageDown, with Shift and Primary; Primary+A selects all and Space selects; type-ahead.
  - **Gamepad.** The D-pad moves, A activates.
  - **Activation.** Enter, A or a double click emits `activated`.
  - **Signals.** `selectionChanged`, `currentChanged` (a `std::optional<ItemKey>`: `nullopt` when no row is current any more) and `activated`. On a touch screen a tap selects on release, and a pan never selects.
  - **Context menus.** A view's context menu (`setContextMenu`) opens on a right click at the clicked row (which it selects first), and on the Menu key or Shift+F10 at the current row.
  - **TreeView.** It expands lazily (`expanding` is emitted before a node's children are read, so a lazy model can fill them in), remembers expansion per key, and reads only the children it shows. Right and Left expand, collapse and move between parent and child, and the branch arrow toggles (with Alt, the whole subtree).
- **Scrolling** (`<widgetbox/scroll_area.hpp>`):
  - **Keyboard scrolling.** `setKeyboardScroll(wb::KeyboardScroll::Auto)` is the default. A ScrollArea that overflows and has no focusable descendant becomes a Tab stop. A mouse or pen press on it, its scrollbars included, focuses it. While it has focus, the unmodified arrow keys and the D-pad scroll it; modified ones are left to shortcuts. `Always` and `Never` override this.
  - **Kinetic scrolling.** A touch pan released fast keeps scrolling with exponential decay. A tap stops the fling and clicks nothing.
- **Input:** `PointerEvent` carries `clicks` (the platform's click count on a Down; SDL3 fills it from the OS double-click settings) and `mods`. When the platform does not count, as with touch, the window counts within `Context::doubleClickInterval()` (default 0.5 s), touch by pointer type rather than by finger.
- **Layout:** `Context` runs a second layout round in the same update for windows that an `afterLayout()` hook invalidated, so rows bound there show without a blank frame.

```cpp
auto names = std::make_shared<wb::StringListModel>(std::vector<std::string>{"Alpha", "Beta", "Gamma"});
auto& list = root.add<wb::ListView>();
list.setModel(names).setSelectionMode(wb::SelectionMode::Multi);
list.onActivated([&](wb::ItemKey row) { std::printf("open %s\n", names->at(row).c_str()); });
```

The `widgetbox_data_views` example (an asset browser, see Layer 2b-2) keeps a list of 100 000 rows with a context menu bound to commands. Known limits:

- Rows have one height per view; variable row heights are out of scope.
- Offsets are floats in layout units, so a list beyond about 400 000 rows of 20 units loses sub-unit row placement.
- A tree `reset` keeps the remembered expansion, because its ids are stable; `setModel` forgets it.

### Layer 2b-2: tables, thumbnail grids, drag and drop

Layer 2b-2 completes the data views and adds one drag-and-drop framework, again all in `widgetbox::core`.

- **TableView** (`<widgetbox/table_view.hpp>`): a sticky `TableHeader` above a virtualized `TableBody` (siblings, so the header never scrolls away), showing a `ListModel`'s columns. Columns are `TableColumn` descriptions (title, width, minimum width, alignment, the model column, an optional `less` comparator and an optional per-cell `ItemDelegate`). Drag a section's edge to resize it (a double click fits it), drag a section to move the column, click it to sort. Sorting is a view-side permutation: keys stay model rows, so the selection and current row follow their data, and rows inserted while sorted land in sorted position. Without a comparator a column sorts by `naturalLess` ("file2" before "file10"). The last column stretches to the viewport by default; wider columns scroll horizontally with the header in step. `body()` gives the rest of the `ItemView` API.
- **GridView** (`<widgetbox/grid_view.hpp>`): a virtualized thumbnail grid of a `ListModel`'s column 0 (icon above, text below), flowing `setCellSize` cells `setCellSpacing` apart into as many columns as fit, with 2D keyboard navigation and marquee (rubber-band) selection in `Multi` mode. A resize keeps the first visible row at the top. Icons with `monochrome = false` draw in their own colours, so `Context::createTexture` thumbnails work as they are.
- **Drag and drop** (`<widgetbox/drag_drop.hpp>`): one session per Context. `widget.setDragSource(prepare)` makes any widget a source (a mouse or pen press that moves 4 units; on touch a long press, so a quick swipe still pans), `widget.setDropHandler({over, leave, drop})` makes any widget a target, and subclasses use the protected `dragOver`, `dragLeave`, `drop` and `startDrag`. A `DragData` carries text by format, in-app values (`std::any`) and files. The proposed action is Move, Copy with Ctrl, Link with Ctrl+Shift; on Apple, Option copies and Option+Cmd links. A preview follows the pointer and the cursor shows `NotAllowed` where nothing accepts; Escape (Back on Android, B on a gamepad) cancels; scroll areas auto-scroll near their edges (`ScrollArea::autoScroll`). The source's `DragOptions::finished` gets a `DragResult`: the action taken, the window the drag ended over (null outside every window) and, where the platform reports window positions, that point on the desktop.
- **Item views as sources and targets**: `setDragEnabled(true)` drags a view's selected rows (`kItemsFormat`, a `DraggedItems` value, plus their texts), and `setDropEnabled(true)` shows a drop indicator between rows or on an item and emits `dropped` with a `DropPosition` (a tree's parent and child index); the host changes the model. A tree host moves items with `TreeStore::move`, which keeps their expansion and selection. While a drag runs, the source view keeps its `DraggedItems` keys on the same data when the model changes (rows inserted or removed above shift them, removed rows leave; a model reset cancels the drag). A sorted table refuses reorders of its own rows by default (the sort would put them back); drops on its rows and a host's own filter still work.
- **Between windows and from the OS**: where the platform reports window positions (`PlatformBackend::windowOrigin`, `windowScale` and `windowAt`, in one global desktop space; implemented by the SDL3 backend except on Wayland), a drag crosses into another window of the same Context, also between displays of different scales. Files and text dropped from other apps arrive as `OsDropEvent`s and run the same session (`DragEvent::fromOs`). Dragging out to other apps is not in Layer 2.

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

The `widgetbox_data_views` example is an asset browser built only from these blocks: a folder tree (folders reorder by drag, assets dropped on a folder move into it, and the status line counts the current folder's assets), a grid or table of 100 000 assets with colour thumbnails, and an inspector field that takes asset drags and files from the OS.

Release notes (source changes for code written against Layer 2b-1):

- `wb::Event` gained `OsDropEvent`. Code that `std::visit`s an `Event` exhaustively must handle it; widgets never receive it (the drag session does).
- `ItemView::keysAreIndices()` became two protected hooks: `keysShiftWithRows()` (a model insert or remove shifts the keys after it) and `contiguousKeys()` (the Shift-range fast path). A subclass that overrode `keysAreIndices` overrides both; one whose keys move independently of its rows books shifts with `shiftKeys(first, delta)` and announces a reorder with `itemsReordered(count)`. The new public `keyOfIndex(index)` maps a view index to its key (a sorted table's drop index).
- `TreeStore::move` emits `TreeModel::childMoved` once, after the move, instead of `childrenRemoved` followed by `childrenInserted`. Handlers that watched the pair for moves connect to `childMoved`; a `TreeView` keeps a moved item's expansion and selection. A host model that still emits remove plus insert works as before (the view forgets the item's expansion and selection).

### Layer 2c-1: docking in a window

Layer 2c-1 adds Unity-like docking inside one window, again all in `widgetbox::core` (the reserved `widgetbox::editor` target was ruled out for it: the dock drag runs through core's drag session and input routing). Tear-off into OS windows and re-docking across them follow in Layer 2c-2.

- **TabBar** and **TabView** (`<widgetbox/tab_bar.hpp>`): general tabs, usable without docking. Tabs with an icon, a close button and a tooltip; reorder by dragging, drag-out (`dragStarting`), shrinking towards a minimum width, then a scrolling strip with an overflow menu listing every tab; a touch long press drags, a swipe scrolls. A `TabView` pairs a bar with pages; Ctrl+Tab, Ctrl+Shift+Tab, Ctrl+PageDown and Ctrl+PageUp cycle them (physical Ctrl on every platform).
- **Dock layout model** (`<widgetbox/dock_layout.hpp>`): `DockLayout` is plain data (a main tree of horizontal and vertical splits with weights and tab stacks, floating areas, closed panels with their state, the maximised panel) with pure operations (`dockPanelsAt`, `floatDockPanels`, `normalizeDock`, ...) and a text format, `serializeDockLayout` and `parseDockLayout`.
- **DockSpace, DockArea, DockStack, DockPanel, DockFrame** (`<widgetbox/dock.hpp>`): `space.addPanel("scene", "Scene", {"hierarchy", wb::DockSide::Right, 0.75f})` makes a `DockPanel` (a vertical box: add its content to it) docked beside another panel. The DockSpace rebuilds its stacks and `Splitter`s (tagged `dock`) from the model after every change, moving panels with `moveTo`, so their content, state and focus survive. Drag a tab (or a stack's empty tab-strip area, for the whole stack) onto a tab bar, a stack's centre or sides, the area's edge or the explicit markers, with a live preview; release it over no target to float it in a `DockFrame` (moved by its empty tab strip, resized by its edges and corners, docked back by dropping on a marker while it moves, or by "Dock Back"). Escape cancels a drag, a move or a resize. A double click on a tab maximises its panel; the tab menu offers Maximize/Restore, Float, Dock Back, Dock To... (Layer 2c-2) and Close (`setTabMenuBuilder` replaces it). Panels can be closed (`setCanClose` may refuse), shown again where they were (`showPanel`), made non-closable or non-floatable.
- **Layouts as text**: `space.saveLayout()` returns the layout with each panel's `setStateSaver` output; `space.restoreLayout(text, &errors)` applies it, reusing the widgets of unchanged parts, or refuses it with line-numbered errors and changes nothing. Ids with no registered panel are kept as placeholders (a panel added later with that id lands there); `setDefaultPlacement` says where a closed panel with no remembered place goes back.
- **Toolbar overflow** (`<widgetbox/toolbar.hpp>`): without wrap, a `ToolbarOverflow` chevron replaces the tool buttons that do not fit and opens a menu of their commands (Enter, Space, Down or a click).
- **Press-drag-release menus**: a press on a menu bar title (or a right press opening a context menu) can be dragged into the menu and released on an item to activate it.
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

The `widgetbox_editor_shell` example is a docked editor: Unity's default panels (Hierarchy with a tree, Scene and Game, Inspector, Project and Console; Notes since 2e-1), a Window menu with a checkable item per panel, Save, Load and Reset Layout in the View menu (saved to `layout.wbdock` in the app's preferences folder), and a toolbar in a narrow panel showing its overflow menu.

Release notes (source changes for code written against Layer 2b-2):

- `DragResult` gained `cancelled` (Escape, Back, gamepad B, a pointer Cancel, `cancelDrag`, the window closing) and `pos` (the end point, always set: in `window`'s layout units, or the origin window's when `window` is null), so a source tells a release over nothing from a cancel.
- `PlatformBackend::Cursor` gained `ResizeNWSE` and `ResizeNESW` (appended); exhaustive switches on `Cursor` must handle them. A custom backend maps them to its diagonal resize cursors.
- `Role` gained six roles: `TabBar`, `TabView`, `DockArea`, `DockStack`, `DockPanel` and `DockFrame` (appended); exhaustive switches on `Role` must handle them.
- `Widget::childDetached(Widget& child)` is a new protected virtual, called on the old parent after a child left it by `moveTo` or removal (no user code); `Widget::focusOnPress()` lets a focusable widget keep focus where it is on a press.
- The capturing widget owns the cursor while a mouse or pen press is captured; before, the hovered widget's cursor showed. A widget whose cursor depends on the pointer calls `refreshCursor()`, which now applies to the capturer even when it is not hovered.
- Any `Menu` opened from a pointer Down handler now takes that press (press-drag-release), not only menu bar titles and context menus. The pressed widget then gets `PointerAction::Cancel` instead of its Up and click, so a widget that opens a Menu on Down and expected its own click afterwards must act on the Down (or open the menu on the click).

### Layer 2c-2: tear-off into OS windows

Layer 2c-2 lets panels leave the main window, Unity-style, again all in `widgetbox::core` (only `src/sdl3/` touches SDL). It works in embedded mode too, through optional platform capabilities with documented fallbacks.

- **Tear-off** (`<widgetbox/dock.hpp>`): `DockPanel::setDetachable(true)` opts a panel in. A dock drag released over no target (inside the window or outside it), `floatPanel` and the tab menu's Float put detachable panels in their own OS window: a detached `Window` (`DockSpace::floatWindows()`) whose root holds a floating `DockArea` (`DockArea::osWindow()`), titled after its current panel, opened where the pointer was released. The focused widget keeps focus in the new window, which is raised. Outside every window the drag's ghost is a window-sized borderless OS window that follows the cursor. A panel that is not detachable, or a platform without extra windows, floats in a `DockFrame` as in 2c-1.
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

Release notes (source changes for code written against Layer 2c-1):

- `PlatformBackend` gained `capabilities()` and five optional calls (`moveWindow`, `raiseWindow`, `globalPointerPos`, `setPointerCapture`, `displays`), all defaulted (capabilities all off; `moveWindow` and `setPointerCapture` answer `false`, `globalPointerPos` `nullopt`, `displays` empty, and `raiseWindow` does nothing), so a custom or embedded backend compiles and behaves as in 2c-1.
- `WindowDesc` gained `kind` (`WindowKind::Normal` by default, or `Preview`) and `desktopPos`, appended after `clearBackground`, so designated initializers keep compiling.
- Detached windows close through `Window::requestClose()`, which runs the window's close handler (`Window::setCloseHandler`; the dock's OS floats set one). `wb::App` calls it for a detached window's close request and destroys the window only when it has no handler. An embedded host that called `ctx.destroyWindow` on a close request should route it through `requestClose()` the same way ([embedding guide](docs/guides/embedding-sdl3.md#5-detached-windows-on-the-host-device)); destroying the window directly skips the dock's close action: its panels are parked as closed without asking `canClose` (they survive, and `showPanel` brings them back).
- The built-in tab menu gained "Dock To..." between "Dock Back" and "Close"; code that finds the built-in items by index shifts by one from Close on.
- `wb::sdl3::Platform::windowAt` answers the most recently raised window (created, shown, focused or `raiseWindow`) where windows overlap, instead of preferring the keyboard-focused one.
- `DragPreview` gained the tag `window` (the preview in a Preview OS window); a custom theme styles it with a `DragPreview.window` rule (see [theming](docs/guides/theming.md)).

### Layer 2d-1: editing widgets and file dialogs

Layer 2d-1 adds the widgets an inspector and a desktop tool edit values with, each usable on its own, and file dialogs drawn by WidgetBox. Like 2a-2c it all lives in `widgetbox::core`; only `wb::sdl3::FileSystem` and `wb::App::fileSystem()` (which call SDL) are in `widgetbox::sdl3`. The [editing widgets guide](docs/guides/editing-widgets.md) covers edit sessions, scrubbing, number text, the ComboBox's rules, the colour model, paths and writing a `FileSystem`.

- **Edit sessions**: every value widget reports a gesture as `editBegun`, its value signals, then `editEnded(bool committed)`, so a scrub, a typed entry or a colour drag is one undo entry; Escape cancels it and restores the value.
- **NumberField** and **DragLabel** (`<widgetbox/number_field.hpp>`): Unity-style numeric drag fields. Drag the field (or a `DragLabel` beside it) sideways to scrub it (Shift faster, Alt slower; touch scrubs on a horizontal drag and leaves vertical ones to the scroll area), click it to type a number or an expression (`2*8`); a range, a step, integers, decimals, a prefix ("X") and a mixed state for multi-object editing. Numbers are parsed and written locale-free (a ',' is a decimal point), and a field never holds NaN or infinity.
- **ComboBox** (`<widgetbox/combo_box.hpp>`): an editable drop-down whose list filters as you type (`Contains`, `Prefix` or `ShowAll`) and never takes focus from the field; `itemChosen` and `committed`; `setCustomTextAllowed(false)` keeps the text to the items.
- **ColorPicker** and **ColorButton** (`<widgetbox/color_picker.hpp>`): a saturation-value area, hue and alpha strips, old and new previews, hex, RGB or HSV fields and the host's swatches, with HDR colours (`ColorF`, an intensity in stops); `ColorButton` opens one in a popup as one session (Escape there cancels the whole colour edit). `Painter::fillGradient` draws the gradients with no texture.
- **Form additions**: `TextField::setPassword`, `Checkbox::setIndeterminate` (mixed booleans), `ProgressBar::setIndeterminate`, `Slider::setOrientation(wb::Orientation::Vertical)`, and movable, resizable dialogs (`Dialog::setMovable`, `setResizable`, `setCardSize`).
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

The `widgetbox_editor_shell` example's File > Open... and Save As... show the file dialog, and its Inspector (a property grid since 2d-2) is built from these widgets; the `widgetbox_theme_switcher` example shows one of each in both colour schemes.

Release notes (source changes for code written against Layer 2c-2):

- `Widget` gained `virtual std::optional<TooltipSpot> tooltipAt(Vec2 windowPoint) const` (default `nullopt`) and `struct TooltipSpot { std::string text; Rect anchor; }`: a widget can answer a tooltip per position (it must not throw or change the widget tree). `TabBar` answers per tab through it, so `TabBar::tooltip()` is now only the bar's own tooltip (it no longer follows the hovered tab); item views answer the full text of an elided row or cell.
- `Popup::openNear(anchor, windowRect, placement)` places a popup against a rect instead of the anchor's bounds; `Popup` gained the protected virtual `dismissByKey()` (Escape, Back and gamepad B call it instead of `close()`).
- `TreeModel::hasItem(key)` (default `nullopt`, answered by `TreeStore`): a `TreeView` whose model answers drops removed items from its expansion and selection even while hidden, and a tree drag drops them from its keys. `TreeView` now overrides `afterLayout` and `windowChanged`: a subclass overriding them calls the base.
- `TextField::reservedInsets()` (protected virtual) keeps room inside the padding for a subclass's own drawing; `TextField::setPassword(bool)`.
- `ThemeParseOptions::pathStyle` (default `nativePathStyle()`): theme roots are confined by `isPathWithin` under that style's rules. With Windows rules (the default on Windows) roots compare case-insensitively and refuse device names, streams, 8.3 short names and device or NT namespace paths; with Posix rules (the default elsewhere) a drive `C:` is an ordinary name and `\` an ordinary character.
- `ItemView` gained the protected virtual `rowsActive()`, and its press, tap and long-press paths focus the view only when `focusOnPress()` is true.
- `PlatformBackend` is unchanged: 2d-1 adds no backend member, so custom and embedded backends need no change.

### Layer 2d-2: the property grid and inspector adapters

Layer 2d-2 adds an inspector that grows with the host's engine, in `widgetbox::core`. WidgetBox owns no reflection system: the host describes its types, by hand or with a small optional helper. The [inspector guide](docs/guides/inspector.md) covers descriptors, multi-object editing, edit transactions and undo, custom editors, drops, arrays and `PropertyClass`.

- **The model** (`<widgetbox/property.hpp>`): a `PropertySet` of `PropertyDesc`s, each a name, a type (Bool, Int, Float, String, Enum, Flags, Color, Vector, Path, Object, Array, Custom), a getter and a setter over the objects of a selection (by index), and metadata (category, tooltip, range, step, enum items, file filters, HDR, suggestions, a default value, ...). Values travel as a `PropertyValue` variant, with text forms for Copy and Paste.
- **PropertyGrid** (`<widgetbox/property_grid.hpp>`): a search field above collapsible categories of rows, each the name (a `DragLabel` that scrubs numbers) and a fitting 2d-1 editor. Several objects at once, with mixed values shown where they differ (per vector component and per flag bit); nested objects and arrays with add, remove, reorder by dragging a grip, and paging; custom editors for host types (`setEditor`), which can also replace any built-in one; drops onto fields (an asset onto a reference, `meta.acceptDrop`); a row menu with Copy, Paste and Reset to Default. Each gesture (a scrub, a typed entry, a colour session, an array change) is one edit transaction, and one entry of an `UndoStack` given with `setUndoStack`. Host callbacks may throw, re-enter or remove the grid.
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

Release notes (source changes for code written against Layer 2d-1):

- `Role` gained `PropertyGrid`, `PropertyRow` and `PropertyCategory` (appended); exhaustive switches on `Role` must handle them.
- `UndoStack` gained `Signal<> destroyed`, emitted first in its destructor (handlers may read the stack but not change it), and `historyRevision()`, which counts the moves through the history (each `undo()` and `redo()` that acted, and each `clear()`; pushes, merges, macros and limit drops leave it), so an observer tells an undo or redo from a push.
- `UndoBinding` fixes: a command removed from its registry while bound gets its bind-time label back (rebinding it no longer stacks the "Undo" prefix), and releasing a binding restores each command's label and enabled state in its own try, so a throwing `changed` handler on Undo no longer leaves Redo with a stale label.
- The built-in themes, and the theme switcher's `widgets.wbtheme`, gained rules for `PropertyGrid`, `PropertyCategory`, `PropertyRow` and the `Label` tags `property-error` and `property-note` ([theming](docs/guides/theming.md)).

### Layer 2e-1: the text editor

Layer 2e-1 adds a general multi-line text editor, usable on its own for logs, consoles, notes and descriptions, in `widgetbox::core`. The [TextEdit guide](docs/guides/text-edit.md) covers the document model, undo, the keys and gestures, read-only logs, wrapping, search syntax and its limits, the find bar and the statistics.

- **TextDocument** (`<widgetbox/text_document.hpp>`): the text, stored in a piece table (a balanced tree of pieces over the loaded text and an append-only buffer, with line-start indexes), so edits cost O(log pieces) plus the bytes touched, also in large files. Positions are a line and a byte column in that line's UTF-8; lines end in `'\n'` (CR and CRLF are normalised on the way in, invalid UTF-8 becomes U+FFFD, and `textWithLineEndings()` writes the file's line ending back). Edits are batches of non-overlapping replacements (`applyEdits`), announced by `adjusting` (views map their selections) and then `changed`. It holds the undo history, with typing and deleting runs merged, explicit groups, a group limit and a byte limit; several views may share one document (`std::shared_ptr`) and its history.
- **TextEdit** (`<widgetbox/text_edit.hpp>`): a virtual `ScrollArea` view of a document that lays out and paints only the rows in view. IME composition, the clipboard, multiple cursors (Alt+click, Primary+D, Shift+Alt+Up/Down) and column selection (Alt+Shift+drag), undo and redo restoring the selections, Tab indenting (Primary+Tab leaves the editor), soft wrapping at the viewport's width with a tailored UAX #14 subset (`setWrapMode(wb::WrapMode::Viewport)`), a configurable tab width, a placeholder, and read-only mode. For logs, `appendText` adds at the end without touching the undo history and follows the tail, and `setLineLimit` drops the oldest lines.
- **Find and replace** (`<widgetbox/text_search.hpp>`, and TextEdit's find bar, `TextFindBar`): literal, case-sensitive, whole-word and regular-expression search. The regular expressions run on WidgetBox's own linear-time engine (a Pike VM: no backtracking, no recursion on the input, one line per match, a step budget), not `std::regex`. Primary+F opens the bar, Primary+H adds the replace row; the matches are found in budgeted slices across frames, the visible lines first; Replace All is one undo step. `findAll` and `findNext` also work on a document without a view.

```cpp
auto& console = panel.add<wb::TextEdit>();
console.setReadOnly(true).setLineLimit(10000).setWrapMode(wb::WrapMode::Viewport);
console.appendText("Build started");  // keeps the undo history; follows the tail when at the bottom
console.appendText("\nCompiling 12 files");  // each later line starts with its '\n': the newest is last

auto& notes = panel.add<wb::TextEdit>("first line\nsecond line");
notes.setPlaceholder("Notes");
notes.onEdited([&] { markDirty(); });  // user edits only: never appendText or setText
notes.setSearch("line", {.wholeWord = true});  // highlights the matches; Primary+F opens the bar
```

The `widgetbox_editor_shell` example's Console is a read-only TextEdit that receives its status messages, and its Notes panel (tabbed with Scene) is an editable one with the find bar; the `widgetbox_theme_switcher` example shows a TextEdit with its find bar open in both colour schemes, and the mobile smoke app builds and paints one on the device.

Known gaps: UAX #9 bidirectional reordering, the table-driven parts of UAX #29 graphemes (Prepend, SpacingMark, Indic conjunct breaks) and of UAX #14 line breaking (every class beyond TextEdit's subset; Labels and `TextOptions::wrap` still break at spaces only) are owned by the text module (`FontSystem`): TextEdit takes every caret x from `FontProvider::caretStops` and moves in logical order, so it inherits a fix there unchanged. Until then pure right-to-left lines work, but neutrals and digits inside a right-to-left run still reverse. Search folds ASCII case only (full Unicode case folding needs tables; owned by core search), matches within one line, and has no search-in-selection. Apple-native text keys (Option+arrows, Cmd+arrows) are open for TextField and TextEdit together. On touch, `TextEdit` and `TextField` select on a long press (a touch hold), with drag handles and the edit bar (Layer 4b, [gestures guide](docs/guides/gestures.md#9-long-press-context-menus-and-text)); a field that cannot take focus, such as a read-only log, does not take the hold. The extension hooks (styled ranges, decorations, gutters, folding, anchored pop-ups, input plug-ins) and the property grid's multi-line string editor came in Layer 2e-2 (below).

Release notes (source changes for code written against Layer 2d-2):

- `Role` gained `TextEdit` (appended); exhaustive switches on `Role` must handle it.
- `ScrollArea` gained the protected virtual `offsetRequested()` (called by `setScrollOffset` before it stores its request, so a subclass drops state the explicit offset replaces; it must run no user code). `Widget` gained the protected `refreshTextInput()`, for a widget whose `acceptsTextInput()` answer changes while it is focused.
- TextField's word classes (what Primary+Left/Right and double clicks treat as a word) moved to the internal `src/core/text_segment.hpp`, shared with TextEdit and search, with no change in behaviour.
- TextField: an IME commit is now an undo step of its own (typing right after it no longer merges into it), also when the commit arrives right after an empty composition.
- The built-in themes, and the theme switcher's `widgets.wbtheme`, gained rules for `TextEdit` (parts `thumb`, `selection`, `placeholder`, `current-line`, `find-match`, `find-current`), `TextFindBar`, `FindToggle` and the `Label` tag `find-error` ([theming](docs/guides/theming.md)).
- `PlatformBackend` is unchanged: custom and embedded backends need no change.

### Layer 2e-2: TextEdit's extension hooks

Layer 2e-2 adds the public hooks a code editor is built from, on `TextEdit`, in `widgetbox::core`; Layer 2f's `widgetbox::code` (lexers, completion, diagnostics; below) is built from them alone, which a contract test checks. The [TextEdit guide](docs/guides/text-edit.md), sections 8 to 15, covers each hook's data model, mapping rules, theme classes and signals, and how to build a code module from them.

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

Known gaps: the line being composed by an IME is painted without spans (kept so by Layer 2f-1: it is drawn plain and underlined, as TextField draws it); inline widgets and hints between characters (inlay hints, code lens), a minimap, per-span font sizes and italics, sticky scroll and split views inside one TextEdit are out of scope.

Release notes (source changes for code written against Layer 2e-1):

- `Painter::glyphRun` gained an overload taking one colour per glyph (`std::span<const Color>`, of `run.dst.size()`; an alpha-0 colour skips its glyph). A call passing `{}` as the colour is now ambiguous: name the type.
- The property grid's `"text"` editor key is built in: a host that registered its own `"text"` key now replaces the built-in editor, and an empty `create` restores the built-in instead of removing the key.
- `Widget` gained the protected virtual `contextMenuFor(target, windowPoint)` (the window asks the target and its ancestors which menu a context click or key opens; the default answers `contextMenu()`, so nothing changes unless overridden) and the protected `tooltipSpotsChanged()` (a widget whose `tooltipAt` answers changed without the pointer moving hides the shown tooltip).
- `Popup` gained `moveNear(windowRect)`: re-places a popup opened with `openNear` without raising it or emitting anything.
- `TextEdit` now keeps its own context menu (a right click on the text opens it; a menu the host sets with `setContextMenu` still wins). A context menu set on an ancestor no longer opens over a TextEdit's text unless the TextEdit calls `setEditMenu(false)`, which turns its own menu off. Its `styleParts()` gained `gutter`, `line-number`, `line-number-current`, `fold-marker` and `fold`. `TextEdit::rectAt` gained a defaulted second parameter, `rectAt(p, bool trailing = false)`: calls compile unchanged, but code taking `&TextEdit::rectAt` sees a new member-function pointer type. `TextEditStats` gained `spansMapped`, `decorationsMapped`, `decorationsPainted`, `markersMapped` and `foldsMapped` (appended).
- `EditMerge::Join` is documented to join across `breakUndoMerge` and `beginUndoGroup`; `TextEdit::applyEdits(..., Join)` outside an input event records as `Never`.
- `<widgetbox/widgetbox.hpp>` includes the new `<widgetbox/text_edit_hooks.hpp>`.
- The built-in themes, and the theme switcher's `widgets.wbtheme`, gained rules for TextEdit's new parts and for `TextDecoration.error`, `.warning`, `.info`, `.hint`, `.highlight`, `.box` and `GutterMarker.error`, `.warning`, `.info`, `.breakpoint` ([theming](docs/guides/theming.md)).
- `PlatformBackend` is unchanged: custom and embedded backends need no change.

### Layer 2f-1: the code module

Layer 2f-1 adds `widgetbox::code`, an optional library (`option(WIDGETBOX_CODE ... ON)`, the package component `code`) that turns a `TextEdit` into a code editor, built from Layer 2e-2's public hooks alone; the toolkit is complete without it. The [code module guide](docs/guides/code.md) covers the lexers, the highlighter's algorithm and budgets, the editing plug-ins, the language-service interface (with a host service walked through), `CodeEditor`, snippets, theming and the limits.

- **Lexers** (`<widgetbox/code/lexer.hpp>`): hand-written, incremental, one line at a time (`lexLine(line, inState) -> outState`), for Lua 5.4, Python 3.12, C and C++26, and C# 12 (`luaLexer()`, `lexerForName("python")`, `lexerForPath("main.cpp")`); a public interface, so a variant such as Luau is the host's. No tree-sitter.
- **Highlighter**: re-lexes from an edited line until the lexer state matches again, the view first and the rest in idle slices of bounded lines and bytes, so typing in a 100 000-line file lexes a line.
- **Editing plug-ins**: auto-indent (with electric dedent), bracket and quote pairing, and line commands (Alt+Up/Down move, Primary+Shift+D duplicate, Primary+/ and Primary+Shift+/ comment toggles), each one undo step at every caret.
- **Language services** (`<widgetbox/code/language_service.hpp>`): the host's own completion, diagnostics, hover, signature help, go-to-definition and formatting sources (engine API symbols, say), asynchronous through `Reply<T>` callbacks that go stale and never stall the UI thread. Layer 2f-2's LSP client plugs into the same interface.
- **`CodeEditor`**: composes the above on a TextEdit with line numbers, folding by indentation, a completion list with LSP snippets and tab stops, squiggles and gutter markers, hover cards, a signature hint and the keys (Primary+Space, F12, Shift+Alt+F, F8). It embeds the monospace JetBrains Mono (SIL OFL 1.1) and registers it, so code looks right out of the box.

```cpp
#include <widgetbox/code.hpp>

auto& script = panel.add<wb::TextEdit>(source);
wb::code::CodeEditor code(script, {.uri = "file:///game/main.lua", .lexer = wb::code::luaLexer()});
code.addService(std::make_shared<EngineApiService>(ctx));  // a wb::code::LanguageService of the host's
```

The `widgetbox_editor_shell` example's Script panel is a Lua editor with a host service for a game's Engine API (completion with snippets, hover, signature help, go-to-definition and an unknown-member warning), driven by its smoke run through real input. The `widgetbox_theme_switcher` example's TextEdit is a C++ sample coloured by the theme files, and the mobile smoke app highlights a line of Lua on the phone (`WB_SMOKE code-ready`). Everything here runs on Android and iOS.

Known gaps: no semantic tokens, server folding ranges, code actions, rename, references, symbols, inlay hints or code lens (the hooks exist); no built-in formatter per language (formatting is a service's); the line being composed by an IME is drawn plain (as TextField draws it) and coloured again at the commit. The LSP client is Layer 2f-2 (below).

Release notes (source changes for code written against Layer 2e-2):

- `TextChange` gained `remaining` (appended): the changes still to come in the same `applyEdits`, undo or redo call, so a `changed` handler can batch per call.
- `TextEdit` gained `spanGeneration()` (changes whenever every span is dropped: `setDocument`, the document's reset), `runAsInputEvent(fn)` (runs host code as an input event), `spanMemoryBytes()` (the span layers' storage), `kMaxSpansPerLine` (65 535 spans a line per layer; the rest are dropped after sorting) and the `pointerMoved` signal (from the pointer handler, the cluster under a hovering mouse or pen each time it changes; nullopt off the clusters). Span layers now keep their spans in one pool per layer (at most 26 bytes a line for one span, 90 for five), so the span `lineSpans` returns is valid only until the layer's spans or the document next change. `TextEditStats` gained `spanCompactions` (appended).
- `wb::text::FontSystem` gained `hasFamily(family)`.
- The built-in themes, and the theme switcher's `widgets.wbtheme`, gained rules for the eleven syntax classes (`TextSpan.keyword` ... `TextSpan.decorator`; `$syntax-*` custom tokens in the example files), `TextEdit.code` and `Label.code-hover-code` (`"JetBrains Mono"`), `TextDecoration.snippet`, `Label.active-parameter` and `Label.code-signature-doc` ([theming](docs/guides/theming.md)). A TextEdit tagged `code` now uses JetBrains Mono when `widgetbox::code` registered it, and the default family otherwise.
- `PlatformBackend` is unchanged: custom and embedded backends need no change.

### Layer 2f-2: the LSP client

Layer 2f-2 adds a Language Server Protocol client to `widgetbox::code`, as a language service: a `CodeEditor` that adds it gets a language server's completion, diagnostics, hover, signature help, go-to-definition and whole-document formatting through the same lists, squiggles and cards as a host service. It works with clangd, Pyright, lua-language-server and the stdio C# servers (csharp-ls, OmniSharp); the user installs them. The [code module guide](docs/guides/code.md), section 13, covers starting a client, the presets, states and failures, restarting, the lifetime rule, the threading model, the limits and how a host writes another transport.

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

Release notes (source changes for code written against Layer 2f-1):

- New core header `<widgetbox/process.hpp>` (`IoStatus`, `IoResult`, `ProcessSpec`, `ChildProcess`, `ProcessLauncher`), included by `<widgetbox/widgetbox.hpp>`. `wb::sdl3::ProcessLauncher` and `App::processLauncher()` are new. `ChildProcess::releaseThreadResources()` (a no-op by default): a host that uses `wb::sdl3` children on a thread of its own calls it before the thread ends, and wrappers forward it.
- The SDL backend's first child-process launch sets `SIGPIPE` to ignored for the whole process when it was still the default (a host handler is kept). The host must not ignore `SIGCHLD` or reap children it did not start. Only the direct child is killed, so a server started through a wrapper script must `exec` it.
- `wb::App` now runs `SDL_Init` under a lock shared with child processes, and closes the pipes of every child still alive right before `SDL_Quit` (a child may outlive the App). A host that calls `SDL_Quit` itself must destroy its children first.
- New option `WIDGETBOX_CODE_LSP` (ON; forced OFF on Android and iOS) and the public definition `WB_CODE_HAS_LSP`. With it, `widgetbox::code` links `Threads::Threads` publicly and the installed package calls `find_dependency(Threads)` for the `code` component. `<widgetbox/code.hpp>` now also includes `json.hpp` and `uri.hpp`, and with the client `lsp_client.hpp` and `lsp_servers.hpp`.
- `CodeEditor`: when a superseded reply's `onStale` callback edits the document, the next request is rebuilt at the document's current revision (completion and signature help) or the round ends (hover, definition, formatting), so no service receives a request older than the document.

### Layer 3a: animation

Layer 3a adds motion for game UI and polished tools, with no relayout: a moving value repaints and nothing else. The [animation guide](docs/guides/animation.md) covers it all; the theme-file grammar is in the [theming guide](docs/guides/theming.md), section 6.

- **Transforms and opacity** on every widget (`setRenderTransform`, `setOpacity`; `<widgetbox/transform.hpp>`), applied at paint time around the layout. Drawing stays crisp: primitives and text are generated at the transformed scale (up to 16x), slides stay pixel-aligned and rotated edges are anti-aliased. Input follows the drawing: a click lands on a rotated or scaled button where it is drawn.
- **Animations** (`<widgetbox/animation.hpp>`, `<widgetbox/easing.hpp>`): keyframe tracks as plain data, an `Animator` driven by `Context::update(dt)` (time scale, redraw on demand, zero allocation per frame), handles, and a builder: `wb::animate(panel).slideFrom(wb::Edge::Left).fade(0, 1);`. The newest animation of a property wins. Style colours, radius and host properties (`setAnimatableProperty`) animate too; `Tween` and widget ticks serve custom widgets.
- **Triggers**: `on-appear`, `on-disappear` (exit animations: the widget leaves as a ghost, at most 5 s), `on-enter` and `on-leave`, in code (`StylePatch`) or a theme file's `@animation` blocks, retimed live by hot reload; `transition-ease` shapes state transitions.
- **HUD widgets** (`<widgetbox/hud.hpp>`): `ValueBar`, a health bar with a lagging damage bar and a heal bar, and `Counter`, a score that counts to each new value.

```cpp
wb::animate(card).scaleTo(1.1f).then().scaleTo(1);   // starts at the ';'
health.setValue(health.value() - 17);                // the fill drains, the lag bar follows
```

```wbtheme
@animation pop-in { duration: 0.3; ease: out-back; from { opacity: 0; scale: 0.8 } }
Panel.menu { on-appear: pop-in }
```

The `widgetbox_hud_demo` example is a game HUD: a health bar and a score counter driven by buttons, an icon spun by the builder, a menu that staggers in and a pause panel that fades out, from `examples/hud_demo/hud.wbtheme` (edit it while the demo runs). Its smoke test (`example_hud_demo_smoke`) presses Damage and checks the bar. Desktop only, like the other examples except the hello world.

Known limits: above a transform scale of 16 the drawing stretches by `s / 16`; rotated text from `wb::text`'s `FontSystem` is resampled (it has no SDF glyphs yet); a clip under rotation clips to its bounding box, and a translucent parent's overlapping children show through each other (3c's layers add exact clipping and group opacity); an open popup follows a moving anchor only at the next layout. Toast, Dialog, Popup and Menu closes do not play exits yet.

Release notes (source changes for code written against Layer 2f-2):

- **`Widget::remove()` now takes `Transition`, defaulting to `Transition::Animated`**, and `setVisible(bool)` means `setVisible(bool, Transition::Animated)`: on a widget whose style has an `on-disappear` animation, both play it before the widget goes. Nothing changes until a theme or style sets that trigger. The toolkit's own removals and hides pass `Transition::Immediate`; code that removes or hides widgets and needs them gone at once under such a theme does the same. New: `Widget::exiting()`, and `setVisible(true, Transition::Immediate)` shows without the appear animation.
- **Positions are in the widget's own frame.** Every `PointerEvent`, `ScrollEvent` and `DragEvent` a widget receives, `tooltipAt`'s point and `contextMenuFor`'s point are in the frame of its `bounds()`, which is the window's whenever nothing in its chain is transformed (so existing code sees no change). `visibleBounds()` is in that frame too; window-space checks use the new `visibleAt(windowPoint)`. A widget that passes a handler position or own rect to a window API (`Popup::openAt`, `openNear`, `showContextMenuAt`) maps it with `mapToWindow`/`mapRectToWindow` (both identity without transforms).
- **The `Effect::Shadow` `uv` contract** (`draw.hpp`, `backend.hpp`): each Shadow vertex's `uv` is its offset from the shadow rect's centre in the shadow's own frame, and backends evaluate the blurred rounded rect at `uv` against a rect of `shadowRect`'s size centred at 0, so shadows rotate with their widget. The SDL3 renderer's `ui.frag` (and its SPIR-V, MSL and DXIL) implement it; a custom backend that drew shadows from vertex positions must follow it.
- `Painter` gained `pushTransform`/`popTransform`, `pushOpacity`/`popOpacity`, `transform()`, `opacity()`, `baseScale()`, `degenerate()` and `rasterStep`; `scale()` is now the raster scale under a transform (the base scale otherwise, as before). A Painter is move-only.
- `Style` gained `transitionEase` (default `Ease::Smoothstep`, the previous curve) and `triggers`; `StylePatch` gained `transitionEase`, `onAppear`, `onDisappear`, `onEnter` and `onLeave`; `Theme` gained `setAnimation`, `animation(name)` and `animationNames()`.
- `Context` gained `animator()`; `timeUntilNextTimer()` also reports delayed animation starts and sleeping ticks. `Widget` gained the transform, opacity and mapping functions, `setAnimatableProperty`, `clearAnimatedStyle`, and the protected `startTicking`, `tick`, `sleepTicking` and `wakeTicking`.
- New public headers `transform.hpp`, `easing.hpp`, `animation.hpp` and `hud.hpp`, all included by `<widgetbox/widgetbox.hpp>`. No enumerator is named `None` (X11 defines it): `Ease::Linear`, `AnimFill::Hold`, `Transition::Immediate`.
- The built-in themes, and the theme switcher's `widgets.wbtheme`, gained the `ValueBar` rules (track, `fill`, `lag`, `gain`). The built-in themes define no animations or triggers.

### Layer 3c: layers and effects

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

The `widgetbox_effects_gallery` example shows every effect, a backdrop over a moving pattern and a custom shader through `wb::App`, or with `--vulkan` on `wb::vulkan`'s `Presenter`. Its smoke tests (`example_effects_gallery_smoke`, headless, and `example_effects_gallery_vulkan_smoke`, label `gpu`) run 120 frames. The Android smoke apps read back a pixel of a glow's halo on the device.

Release notes (source changes for code written against Layer 3b):

- New public header `effects.hpp` (in the umbrella), and `texture_id.hpp`, which now holds `TextureId`. `Style` gained `effects`; `StylePatch` gained `spread`, `colorEffect`, `deform`, `backdrop`, `shader`, `isolate`, `clearEffects` and the per-slot `clearSpread`, `clearColorEffect`, `clearDeform`, `clearBackdrop` and `clearShader`. `Widget` gained `setEffects`, `effects`, `serial` and `isTicking`. `AnimProperty` gained `EffectAmount` (13) to `EffectColor` (20).
- **Draw data:** `Effect` gained `Layer` and `Backdrop`, `DrawCmd` gained `layer` and `ref`, and `DrawList` gained `layers`. A custom `RendererBackend` that does not composite layers must skip the two new kinds; drawing the rest in order is the plain content. Lists without effects are unchanged.
- `RendererBackend` gained a defaulted virtual `prepareFrame(frames)`, called by `Context::prepareFrame` before the host's command buffer is open. `Painter` gained `beginLayer`, `endLayer` and `backdrop`; inside a layer, `Painter::opacity()` is relative to the layer.
- `Context` gained `registerShaderName` and `shaderByName`; `ThemeParseOptions` gained `resolveShader` (`ThemeFile` fills it). `wb::sdl3`: `RenderTarget::sceneTexture`, `CustomShaderDesc`, `registerShader`, `registerShaderAs`, `releaseShader`, `stats()` and `injectLayerExtentLimit`. `wb::vulkan`: `PrepareInfo` and `SceneImage` (a 4-argument `prepare`), `registerShader`, `registerShaderAs`, `releaseShader`, and the effect counters in `Stats`. Both renderers now need a device that renders to and samples `R16G16B16A16` float.

### Layer 3d: full skinning

Every part of every widget can be drawn from an image, including the parts drawn as shapes until now: a checkbox's tick, a radio's dot, a slider's track, fill and thumb, a scrollbar's track and thumb, a dropdown's arrow, the focus ring. The [skinning guide](docs/guides/skinning.md) covers it all, with the full catalogue of parts.

- **Skins, marks and ring skins** (`<widgetbox/skin.hpp>`): a part's box takes a nine-slice `skin`, its glyph a `mark`, its focus ring a `focus-ring-skin`; `skin-tint`, `mark-tint`, `skin-fit: reveal` (a fill uncovers its image) and `image-rendering: pixelated` (nearest sampling) cascade on their own. The scroll views gained a `track` part.
- **Per state, cross-faded**: a skin per state rule, cross-faded over the state's transition (the old image, then the new one over it).
- **In code**: `Widget::setSkin(part, states, PartSkin)` wins over the theme, per part and per state; `clearSkins()`.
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
play.setSkin("", wb::Hovered, wb::PartSkin{.skinTint = wb::Color{255, 220, 120, 255}});
```

The `widgetbox_skin_gallery` example skins every game-facing widget from `examples/skin_gallery/skins.wbtheme` (pixel art generated at startup and named through a resolver, an 8-frame flame flipbook, an SVG badge at the window's scale, a code skin) through `wb::App`, or with `--vulkan` on `wb::vulkan`'s `Presenter`. Its smoke tests (`example_skin_gallery_smoke`, headless, and `example_skin_gallery_vulkan_smoke`, label `gpu`) run 120 frames. The Android smoke apps read back a skinned checkbox's tick mark on the device.

Release notes (source changes for code written against Layer 3c):

- New public header `skin.hpp` (in the umbrella): `TextureName`, `TextureRef`, `TextureResolver`, `SkinFrames`, `SkinFit`, `PartSkin`, and `NineSlice`, which moved there from `theme.hpp` (which includes it) and gained `name`, `density` and `frames` after its four fields, so aggregate code compiles unchanged. `TextureFilter` is in `texture_id.hpp`.
- `Style` gained `mark`, `focusRingSkin`, `skinTint`, `markTint`, `imageFilter`, `skinFit` and the cross-fade state `skinFrom`, `markFrom`, `skinMix` and `markMix`; `StylePatch` gained `mark`, `focusRingSkin`, `clearMark`, `clearFocusRingSkin`, `skinTint`, `markTint`, `imageFilter` and `skinFit`. `Widget` gained `setSkin`, `clearSkins`, `slotStyle`, `resolvePartIn` and `codeSkinVersion`. `AnimProperty` gained `SkinTint` (21) and `SkinFrame` (22), the builder `skinTint` and `skinFrame`.
- **New parts:** `track` is appended to `ScrollArea`, `TextEdit`, `ItemView` and `GridView`'s parts (no existing index moves); the built-in rules leave it transparent.
- **Draw data:** `DrawCmd` gained `filter` (a renderer must sample `Nearest` commands with a nearest sampler; `planDraws` never merges across it). `Painter` gained `NineSliceDraw` and `nineSlice(dst, NineSliceDraw)` (with a density and the inset rule), and `image` a trailing filter. A cell edge inside the texture is now inset by half a texel when its cell is scaled.
- `Context` gained the texture names (`setTextureResolver`, `textureName`, `resolveTextureName`, `refreshTextureNames`, `refreshTextureName`, `lookupTexture`, `textureNameText`, `textureNameUnresolved`), `largestWindowScale` and `windowScalesChanged`; `Window` gained `paintCount`. `ThemeParseOptions` gained `resolveTextureName` and `imageScale`, `ThemeParseResult` `scaleDependent` and `ResolvedImage` `density`. A ThemeFile now rasterises SVG images at the largest window scale (it was 1 pixel per layout unit) and reloads when that scale changes; SVGs that a host `ThemeFileOptions::imageLoader` decodes are not rasterised at the window's scale (they come back at density 1).
- **Layer caches:** `detail::TextureGenerations` and `detail::layerTextureKeys` replace the single texture generation; `LayerCacheState::generation` became `textures`, and `planEffects` takes the layers' texture keys. Both renderers gained `Stats::samplersCreated`; the Vulkan renderer allocates a second (nearest) descriptor set per texture and external binding.

### Layer 3e: game navigation and input

WidgetBox is now usable with a gamepad, a D-pad and a touch screen as well as a keyboard and mouse. The [game input guide](docs/guides/game-input.md) covers it all.

- **Gamepad events**: axes (`GamepadAxisEvent`), device add and remove with a type (Xbox, PlayStation, Nintendo, generic), more buttons, repeat flags, and a virtual pad for touch controls. `GamepadButton` names are positions: activate is A (south) and back is B (east) in every family.
- **Input families** (`Context::inputFamily()`): keyboard and mouse, touch, and one per pad type, switched by the last input used; mobile apps start in Touch.
- **Stick and D-pad navigation**: the left stick drives focus with hysteresis and repeat (`setNavRepeat`), with focus neighbours, blocks, focus groups (wrap, stop, memory) and `enterFocus()`.
- **Bindings and tabs**: gamepad buttons on commands and `bindButton`; shoulders switch `TabView` pages.
- **`ScreenStack`**: push and pop screens with a back rule (B, Escape, Back) and fade or slide transitions.
- **`ButtonPrompt`**: the right glyph for the current family (built in, or from `@prompts` in a theme file).
- **Presets and overscan** (`wb::presets::tv()`, `handheld()`, `phone()`): scale, font scale, minimum target size, overscan and `Window::safeRect()`.
- **Touch controls**: `VirtualStick`, `TouchButton` and `TouchControls`.
- **Allocation-free in a steady frame**: polling, repeats, held focus moves, a dragged stick and prompt painting.

The `widgetbox_game_menu` example (`examples/game_menu`) is a game menu with a screen stack, tabs, prompts and a touch layer, run with a keyboard, a pad or a touch screen.

### Layer 3f: HUD and world UI

WidgetBox can now place UI on 3D points and in the 3D world. The [HUD and world UI guide](docs/guides/hud.md) covers it all; the library knows nothing of your camera or scene, you give it a projection callback and, for world screens, a texture and a ray hit.

- **`WorldAnchorLayer`** (`<widgetbox/hud.hpp>`): `addAnchored<Label>({.position = p, .fadeNear = 20, .fadeFar = 40}, "Goblin")` follows a 3D point through your `WorldProjector`, with pivot, offset, distance fade and scale, and `Offscreen::Edge` indicators (an arrow at the layer's edge, correct for targets behind the camera). Call `reproject()` each frame; moving anchors never relayout.
- **`TransientLayer`**: damage numbers, short texts and icons that rise, pop and fade, from a fixed pool painted from cached glyph runs, in layout or world coordinates.
- **`Minimap`**: a round or rectangular view of a host map texture, rotating with the heading, with markers and a player arrow. **`Compass`**: a heading strip with ticks, labels and markers. `Painter::imagePolygon` draws the clipped map.
- **`WorldScreen`** (`<widgetbox/world_screen.hpp>`): a window the host renders into a texture and draws on a surface in the world. The host feeds ray hits as uv (`pointerMove`, `pointerButton`, `scroll`); `enterFocus()` redirects keyboard and gamepad input to it, `needsRender()` skips re-rendering an unchanged screen.
- **Allocation-free in a steady frame**: reprojecting anchors, transient spawns, minimap and compass paint, world-screen pointer input and `contentHash()`. The reference HUD (1280 x 720, 20 anchors, a minimap, a compass and about 100 live numbers) takes 75 us a frame on the CPU in the local benchmark, against a 1 ms budget.

```cpp
layer.setProjector([&](wb::Vec3 p) { return camera.project(p); });   // -> optional<Projection>
auto& name = layer.addAnchored<wb::Label>({.position = enemy.pos, .offscreen = wb::Offscreen::Edge}, "Goblin");
numbers.spawnNumber(enemy.pos, 42);                                  // floats up from the enemy
```

The World tab of the `widgetbox_hud_demo` example shows it all: six targets under an orbiting camera with named anchors and two edge indicators, Space for damage numbers, a minimap, a compass and a terminal `WorldScreen` clicked through uv. `example_hud_demo_smoke` also checks the world (`hud-world-ready`).

Release notes (source changes for code written against Layer 3e):

- `Window::contentHash()` is new: a 64-bit hash of the last painted draw data (0 before the first paint), cached per paint.
- `Context::redirectInput(Window*)`, `inputRedirect()` and the `inputRedirectChanged` signal are new: while a redirect is set, keyboard, text-input events and gamepad events go to that window instead of the one the platform addressed (pointer events are unchanged, and the platform's own text input still follows each window's focus). The redirect is a routing overlay: a release whose press was routed before a redirect change goes to the newly addressed window, and a gamepad's held directions stay with the window their events were addressed to. Nothing changes until something sets it (a focused `WorldScreen`).
- `Canvas::setSafeArea(bool)` is new (default off); `Vec3` joined `<widgetbox/geometry.hpp>`; `Painter::imagePolygon` is new.
- New built-in theme rules for `WorldAnchorLayer::arrow`, `TransientLayer`, `Minimap` (whose Circle shape paints its background and border round itself), and `Compass`, mirrored in `examples/theme_switcher/themes/widgets.wbtheme`. A theme that restyles those types by name sees them; others see no change.

### Layer 3g: an example game UI

Layer 3g puts Layers 3a to 3f together in `widgetbox_game_ui` (`examples/game_ui`), and adds the two pieces a game needed that the library lacked. The [game UI guide](docs/guides/game-ui.md) explains the choices.

- **The example**: a main menu, a lobby table, settings with scale presets, a loading screen, an in-game HUD over a 3D scene (name plates, edge indicator, minimap, compass, damage numbers, bars, chat, prompts and touch controls), an inventory with drag and drop, and a pause menu whose card floats over the blurred scene. A terminal in the world is a `WorldScreen` rendered to a texture and clicked through a camera ray. The look is one theme file, `examples/game_ui/assets/game_ui.wbtheme` (skins, animations, triggers and effects). On the desktop it reloads when saved: the file that reloads is the one the app loaded, the working directory's `game_ui.wbtheme` if there is one, else the copy beside the executable, which the source tree's file refreshes only when the target relinks (the guide's section 7).
- **Run it**: `build/examples/widgetbox_game_ui` (SDL_GPU), `--vulkan` (the same game on `wb::vulkan`, in a build that has `widgetbox::vulkan`; otherwise it logs `game-ui no-vulkan` and exits with 77), `--tour` (a scripted walkthrough that logs `game-tour <step>`), `--exit` (stop when the tour ends), `--headless`. Its core links `widgetbox::core` alone; only `host/` touches SDL, SDL_GPU or Vulkan. It runs on Android (SDL_GPU and Vulkan) and iOS (SDL_GPU; Vulkan on iOS is compile-only), and CI plays the tour on the Android emulator and the iOS simulator.
- **`wb::Crosshair`** (`<widgetbox/crosshair.hpp>`): a centred HUD crosshair with four shapes (`Cross`, `Dot`, `CrossDot`, `Circle`), a spread that eases open like a weapon's bloom, a hit marker, and an outline so it reads on any backdrop. It repaints without relayout and allocates nothing.
- **`wb_add_app(... ASSETS <dir>)`**: the files under `<dir>` are reachable by relative path through `wb::sdl3::readFile` and `App::loadTheme` on every platform: copied next to the executable on the desktop, bundle resources on iOS, APK assets on Android (declared in Gradle's `wbApps`). See [WidgetBox on phones](docs/guides/mobile.md), section 2.

```cmake
wb_add_app(my_game SOURCES main.cpp ASSETS ${CMAKE_CURRENT_SOURCE_DIR}/assets)
```

### Layer 4a: gestures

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

### Layer 3 at a glance

- [Animation](docs/guides/animation.md) (3a): render transforms, tweens, animations as data and triggers in theme files.
- [The Vulkan renderer](docs/guides/vulkan.md) (3b): a renderer for engines that own a Vulkan device.
- [Effects](docs/guides/effects.md) (3c): glow, blur, shine, dissolve and the layer cache.
- [Skinning](docs/guides/skinning.md) (3d): nine-slices, flipbooks and a skin for every part.
- [Game input and navigation](docs/guides/game-input.md) (3e): gamepads, input families, focus maps, screens, prompts, presets and touch controls.
- [HUD and world UI](docs/guides/hud.md) (3f): anchors, damage numbers, the minimap, the compass and world screens.
- [Building a game UI](docs/guides/game-ui.md) (3g): all of it in one example, plus the crosshair and shipped assets.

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

`@base dark` regenerates all built-in rules from the tokens, so changing `primary` recolours every widget. Fonts, imports, scoped themes and the image syntax are covered in the [theming guide](docs/guides/theming.md), and skins (images for every widget part, per state, animated, named by the host) in the [skinning guide](docs/guides/skinning.md). The `widgetbox_theme_switcher` example loads its two themes from `examples/theme_switcher/themes/`. There is no hot reload on phones.

## Phones

The same app targets Android (8.0 and later, Vulkan) and iOS (15.0 and later, Metal). Android is verified on an API 33 emulator. iOS is built and run only by CI, on a simulator without a GPU that SDL_GPU Metal accepts: CI runs the iOS apps headless (UIKit window, layout, painting into draw data, suspend and resume, no renderer), and Metal rendering on iOS is not verified by CI; the manual checklist (docs/guides/mobile.md, section 10) has not been run yet. Requirements:

- **Android:** an Android SDK with NDK r30 (`30.0.16248370`), platform `android-36`, JDK 17, Ninja, CMake 3.28+ on `PATH`, and CMake 3.30+ as `cmake.dir`. Add WidgetBox as source (`add_subdirectory` or FetchContent), not with `find_package`.
- **iOS:** macOS with Xcode and CMake 3.30+.

Include `<widgetbox/main.hpp>` in the file that defines `main` (it makes `main` SDL's entry point on phones), and build the app with `wb_add_app` instead of `add_executable`:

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

## Layer 4b: long press and touch selection

A touch long press opens the context menu of the widget under the finger, or hands the finger to a widget that overrides `Widget::acceptsTouchHold`/`touchHeld`. On `TextField`, `TextEdit` and `CodeEditor` it selects the word under the finger, with drag handles (teardrop on Android and desktop, lollipop on iOS, from `GestureSettings::selectionHandles`) and an edit bar of Cut, Copy, Paste, Select All and More.
`SelectionHandle` and `EditBar` are themeable types; `PlatformBackend::hasClipboardText()` lets the bar check Paste without reading the clipboard.
See [Gestures, section 9](docs/guides/gestures.md#9-long-press-context-menus-and-text) and [WidgetBox on phones, section 14](docs/guides/mobile.md#14-touch-selection-layer-4b).

## Layer 4c: keyboard, safe areas and system settings

On Android and iOS the on-screen keyboard no longer covers the field being typed in: `Window::keyboardRect()` is reported by the new `widgetbox::native` module, and the Context scrolls the nearest `ScrollArea`, then lifts the content (`Window::keyboardLift()`), to keep the caret above it. `Widget::setSafeAreaBleed` lets one widget's background reach under the notch and the bars (`Widget::backgroundRect()`) while its content stays inside. The Context follows the system text size (`TextScaleSettings`, on by default on phones), reduced motion (`Context::reducedMotion()`: non-essential animations, state transitions and overscroll stand down; `Animator::StartOptions::essential` opts out) and the dark or light appearance (`App::followSystemAppearance`, `Context::setTheme(theme, seconds)` for the blend).
See [WidgetBox on phones, sections 5, 7, 16 and 17](docs/guides/mobile.md#16-system-settings-layer-4c) and [Theming, section 4](docs/guides/theming.md#4-focus-ring-fonts-and-transitions).

## Layer 4d: haptics, idle, memory and phone files

- Real haptics on Android, iOS and macOS (`native::Platform::haptics()`, installed by `wb::App` wherever the native module is built; it does nothing on other platforms), with a tick for each caret stop a touch selection handle moves over.
- A still window draws no frames (`needsRedraw()` false, no timer); a test holds every built-in widget to it, and the exceptions are documented.
- `Context::trimMemory()` frees text layouts, unused glyph pages, reloadable image copies (`setTextureReloader`) and renderer layer textures; `wb::App` runs it on `LowMemory`.
- Android activity re-creation (an overlay, a display-size change) keeps the app, its `Context` and its widgets running.
- System file pickers on Android (Open, OpenMultiple, Save, with `content://` paths) and iOS (also SelectFolder), plus `sdl3::writeFile` and the app's own storage in `FileSystem::places()`.

See [WidgetBox on phones, sections 3, 18 and 19](docs/guides/mobile.md#18-haptics-idle-pacing-and-memory-layer-4d).

## Layer 4e: screen readers

Every widget describes itself to TalkBack (Android), VoiceOver (iOS and macOS), UI Automation screen readers such as Narrator and NVDA (Windows) and Orca (Linux, AT-SPI), which `wb::App` wires through the native module at no cost while no screen reader is on; custom widgets override `describeAccessibility`, and `WIDGETBOX_APP_A11Y_CHECK=1` lists nameless controls. See [Accessibility](docs/guides/accessibility.md).

## Layer 4g: packaging

`wb_add_app` takes `ICON` (one PNG or SVG, turned into the Android adaptive icon, the iOS app icon set and the desktop window icon and Windows resource), `BUILD_NUMBER`, `ORIENTATIONS`, `PERMISSIONS`, `ANDROID_SOFT_INPUT`, the Android signing key and the iOS team and profile. A desktop configure of a source build generates each app's Android Gradle project and the targets `<app>_apk_debug`, `<app>_apk` and `<app>_aab`; the Xcode generator adds `<app>_xcarchive` and `<app>_ipa`. A nightly workflow builds the store packages (signed with a throwaway key, for inspection only). See [Packaging an app](docs/guides/packaging.md).

## Layer 4h: examples and guides, and Layer 4 closed

The hello world and the game UI have icons and are packaged by the nightly store jobs; the editor shell has an icon and is desktop-only through `wb_add_app`'s `DESKTOP_ONLY` (an Android or iOS build of it is an error). With that, Layer 4 (mobile polish and accessibility, 4a to 4h) is complete. The guides: [phones](docs/guides/mobile.md), [gestures](docs/guides/gestures.md), [accessibility](docs/guides/accessibility.md), [theming](docs/guides/theming.md) and [packaging](docs/guides/packaging.md).

## SDL3 backend

`widgetbox::sdl3` has an SDL_GPU renderer and an SDL3 platform. The renderer targets Vulkan, Metal and Direct3D 12; so far only Vulkan has been run. It is built by default (`WIDGETBOX_BACKEND_SDL3`) and links SDL3 publicly, because `widgetbox/sdl3.hpp` includes `<SDL3/SDL.h>`. `widgetbox/app.hpp` includes no SDL header.

**Owning mode** (`sdl3::Renderer::createOwning`, used by `wb::App`): the renderer creates the SDL_GPUDevice and owns the whole frame. You claim each SDL window with `claimWindow`, and `Context::render` acquires the swapchain textures, clears them, records the frame and submits. Presentation is SDR with VSYNC through a non-sRGB swapchain.

**Borrowing mode** (`sdl3::Renderer::createBorrowing(device)`): the host owns the device, the command buffer and the frame. Per frame the host calls `Context::update`, then `Context::prepareFrame` (which paints and creates every texture the frame needs before the command buffer exists), then acquires `cmd` and records its own passes, then calls `beginFrame(cmd)`, `setTarget` for each window and `Context::render`, which records into `cmd` and never submits; the host submits. See [Embedding WidgetBox in an SDL3 host](docs/guides/embedding-sdl3.md) and the `widgetbox_embedded` example, which also shows an external (host-rendered) texture and a detached window on the host's device.

**Alpha and colour:** vertex colours and RGBA8 texture data are straight (non-premultiplied) alpha and sRGB-encoded, as in CSS. The backend premultiplies RGBA8 on upload and blends with `ONE, ONE_MINUS_SRC_ALPHA`, which is source-over in sRGB-encoded space. R8 textures are coverage or SDF distance. A borrowed target with an `_SRGB` format is supported, but it blends in linear space: opaque colours match, translucent ones do not (50 % white over black reads 188, not 128).

**Clipboard:** `PlatformBackend::hasClipboardText()` (new in 4b; default `!clipboardText().empty()`) answers whether there is text to paste without copying it; the SDL3 platform uses `SDL_HasClipboardText`.

**Threading:** the UI is single-threaded. Only `Context::post` may be called from other threads. It queues the job and calls the wake hook, which pushes one coalesced SDL event, so a blocked loop wakes within milliseconds. From a worker thread, stop the app with `app.context().post([&] { app.quit(); })`.

**Shaders:** the shader sources and their compiled bytecode live in `src/shaders/` (moved from `src/sdl3/shaders/` in Layer 3b), shared by the SDL3 and Vulkan renderers; the bytecode is committed in `src/shaders/compiled/`, so builds never need shader tools. Maintainers regenerate it with `cmake -P tools/compile_shaders.cmake` (add `-DCHECK=ON` to verify the committed files). The tools are pinned: glslang 16.6.0 (tag `vulkan-sdk-1.4.363.0`), SPIRV-Cross (the same tag) and DXC v1.9.2609. It runs on Linux x86_64 and Windows x64.

## Vulkan renderer

`widgetbox::vulkan` (`<widgetbox/vulkan.hpp>`, namespace `wb::vulkan`, Layer 3b) is a second renderer for engines that already have a Vulkan device. It draws the same draw data with the same SPIR-V and the same draw planner as the SDL3 renderer, and matches it within 1 per channel. It is built by default (`WIDGETBOX_BACKEND_VULKAN`) and needs only the Vulkan headers: WidgetBox never links or loads the Vulkan loader. The host passes `vkGetInstanceProcAddr`. The headers come from `WIDGETBOX_VULKAN_HEADERS_TARGET`, an existing `Vulkan::Headers`, the VulkanHeaders or Vulkan packages, or the pinned Vulkan-Headers `vulkan-sdk-1.4.363.0` tarball.

- **Embedded:** WidgetBox records into the engine's command buffers and render passes and never submits. Per frame: `ctx.render()` and `takeFrame()` on the UI thread; `prepare(frame, cmd, slot)` outside any render pass (texture uploads), then `draw(frame, window, cmd, target)` inside the engine's pass (a `VkRenderPass` subpass or dynamic rendering), on the render thread. Frames are immutable snapshots, so the UI and render threads can differ.
- **Render to image and external images:** `renderToImage` draws a window into an image the engine owns (an in-world screen), and `registerExternal` shows an engine image in a widget.
- **Standalone:** `Device` makes an instance and device, and a `Presenter` owns a swapchain, with the Android surface lifecycle (`surfaceLost`, `setSurface`, `Status::SurfaceLost`).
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

Options:

- `WIDGETBOX_TEXT` (default ON): build `widgetbox::text`. With `-DWIDGETBOX_TEXT=OFF` FreeType and HarfBuzz are never downloaded, but `WIDGETBOX_BACKEND_SDL3` (ON by default) still resolves SDL3, which may download about 15.6 MB. A core-only configure that downloads nothing needs `-DWIDGETBOX_TEXT=OFF -DWIDGETBOX_BACKEND_SDL3=OFF`, plus `-DWIDGETBOX_BUILD_TESTS=OFF` when fully offline (the tests download doctest).
- `WIDGETBOX_FREETYPE_TARGET`, `WIDGETBOX_HARFBUZZ_TARGET` (default empty): link this existing target instead of fetching the library. When they are empty, a target the consumer already defined before `add_subdirectory(WidgetBox)` is reused (`freetype` or `Freetype::Freetype`; `harfbuzz::harfbuzz` or `harfbuzz`), so an engine that already builds FreeType or HarfBuzz gets no second copy. Only what is still missing is fetched. If your HarfBuzz target links FreeType, also set `WIDGETBOX_FREETYPE_TARGET` to that FreeType.
- `WIDGETBOX_BACKEND_SDL3` (default ON): build `widgetbox::sdl3`. SDL3 is resolved in this order: `WIDGETBOX_SDL3_TARGET`, an existing `SDL3::SDL3` target, `find_package(SDL3 3.2.0 CONFIG)`, then the pinned 3.4.18 tarball built static.
- `WIDGETBOX_SDL3_TARGET` (default empty): link this existing target instead of finding or fetching SDL3.
- `WIDGETBOX_USE_SYSTEM_DEPS` (default OFF): use installed FreeType, HarfBuzz and SDL3 instead of fetching pinned versions.

### Downloads and offline builds

Unless a target variable, an existing target or `WIDGETBOX_USE_SYSTEM_DEPS` supplies them, FetchContent downloads the pinned release tarballs, checked by SHA256: FreeType 2.14.3 (about 2.7 MB) and HarfBuzz 14.6.0 (about 20 MB), and, with the SDL3 backend, SDL3 3.4.18 (about 15.6 MB). Inter is vendored in `third_party/inter/`, and the image decoders stb_image and nanosvg in `third_party/stb/` and `third_party/nanosvg/`, so they are never downloaded. The tests also fetch doctest and a Hebrew test font.

To configure offline, point FetchContent at local copies of the extracted sources:

```sh
cmake -S . -B build \
  -DFETCHCONTENT_SOURCE_DIR_WIDGETBOX_FREETYPE=/path/to/freetype-2.14.3 \
  -DFETCHCONTENT_SOURCE_DIR_WIDGETBOX_HARFBUZZ_SRC=/path/to/harfbuzz-14.6.0 \
  -DFETCHCONTENT_SOURCE_DIR_WIDGETBOX_SDL3=/path/to/SDL3-3.4.18
```

Or use `WIDGETBOX_USE_SYSTEM_DEPS`, the target variables above, or, for core only, `-DWIDGETBOX_TEXT=OFF -DWIDGETBOX_BACKEND_SDL3=OFF` (and `-DWIDGETBOX_BUILD_TESTS=OFF` to skip the doctest download).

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

- Components: `core` (`widgetbox::core`), `text` (`widgetbox::text`), `sdl3` (`widgetbox::sdl3`, which links `text` when it was built), `code` (`widgetbox::code`, the optional code-editing module, which links `text` when it was built, for its embedded font, and `Threads::Threads` when it was built with the LSP client) and `vulkan` (`widgetbox::vulkan`, which needs the consumer's Vulkan headers: the package finds `VulkanHeaders`, else FindVulkan's `Vulkan::Headers`, and fails the component without them; it never needs the loader). The editor kit (Layer 2: menus, toolbars, dialogs, data views, docking, editing widgets and file dialogs) is in `widgetbox::core`; the `widgetbox::editor` target the design once reserved is retired. The optional code-editing module (Layer 2f) is the separate `widgetbox::code`. No `COMPONENTS` means every installed one. Requesting one that is not installed fails with `WidgetBox component '<name>' is not installed`. The targets and namespace are the same as with `add_subdirectory`.
- WidgetBox libraries are always static, also with `BUILD_SHARED_LIBS` ON.
- A fetched FreeType and HarfBuzz are installed as internal archives in `lib/widgetbox/` (`widgetbox::wb_freetype`, `widgetbox::wb_harfbuzz`), with no headers, so they never overwrite a system `libfreetype`. They are a full FreeType and HarfBuzz, so do not also link another FreeType or HarfBuzz into the same binary: build WidgetBox with `WIDGETBOX_USE_SYSTEM_DEPS` (or the target variables) instead. A fetched SDL3 is installed into the same prefix by SDL's own rules and found from there. With `WIDGETBOX_USE_SYSTEM_DEPS`, the package finds the system FreeType, HarfBuzz and SDL3 again. A system SDL3 is exported as the variant `SDL3::SDL3` resolved to when WidgetBox was built (`SDL3::SDL3-shared` when the system package has a shared library), so the consumer links that variant, and its SDL3 must provide it.
- A component whose dependency is a plain target your project defined before `add_subdirectory(WidgetBox)` cannot be exported. It is not installed, and configure prints `WidgetBox: not installing <component>: <reason>`.
- `WIDGETBOX_INSTALL=OFF` generates no install rules. That is the default when WidgetBox is not the top-level project.
- License files go to `share/doc/WidgetBox/`: `LICENSE` (WidgetBox), `OFL.txt` (Inter), `JetBrainsMono-OFL.txt` (JetBrains Mono, with `widgetbox::code` and text), `nanosvg-LICENSE.txt` (nanosvg), and, with fetched text libraries, `HarfBuzz-COPYING`, `FreeType-LICENSE.TXT` and `FreeType-FTL.TXT`. A fetched SDL3 installs its own license to `share/licenses/SDL3/`.

## Compiler minimums (C++26 mode)

- GCC 15
- Clang 20
- MSVC 19.44
- Apple Clang 17
- Android NDK r30 (Clang 21)

CI builds and tests GCC 15 and Clang 20 at these minimums, and GCC 16.2 and Clang 23 as current compilers. MSVC and Apple Clang are tested at the runner images' versions (Visual Studio 2026 and Xcode 26.6), not at the minimums listed here. CI builds with Android NDK r30 and runs the Android emulator smoke tests (also verified locally on an API 33 emulator). The CI iOS job is meant to build the iOS apps with the runner's Xcode and run them on the iOS simulator; it runs only in CI, and runs the apps headless (no renderer), because the runner's simulator has no GPU that SDL_GPU Metal accepts. Metal rendering on iOS is not verified by CI; the manual checklist (docs/guides/mobile.md, section 10) has not been run yet. Each job and what it proves, how to reproduce one locally, and how to read the status of `main`'s latest run (`cmake -DWAIT=ON -P tools/ci/main_status.cmake`) are in [docs/guides/ci.md](docs/guides/ci.md).

## Third-party notices

- Inter 4.1 (embedded font, vendored in `third_party/inter/`): SIL Open Font License 1.1, see `third_party/inter/OFL.txt`.
- JetBrains Mono 2.304 Regular (embedded by `widgetbox::code`, vendored in `third_party/jetbrains-mono/`): SIL Open Font License 1.1, see `third_party/jetbrains-mono/OFL.txt`.
- HarfBuzz 14.6.0: MIT license, see `third_party/harfbuzz/COPYING`.
- SDL3 3.4.18: zlib license.
- stb_image 2.30: public domain (or MIT), `third_party/stb/stb_image.h`. WidgetBox uses it under the public-domain alternative.
- nanosvg: zlib licence, see `third_party/nanosvg/LICENSE.txt`.
- FreeType: Portions of this software are copyright © 2026 The FreeType Project (https://freetype.org). All rights reserved.

## License

MIT. See `LICENSE`.
