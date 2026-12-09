# API review: editor slice (dock, item views, drag and drop, property grid, command and undo, file dialog and file system, process, theme, theme file, skin)

BREAK-NOW: 6 (5 recommended, 1 optional and low value)
ADDITIVE-LATER: 12
DOC: 3 (plus 4 one-line notes under Other)

Call-site counts are `grep -rn` over src/, tests/ and examples/ (the build-* trees are excluded).

---

## BREAK-NOW

### 1. TreeStore::parentOf / indexOf return a valid-looking value for an unknown key (recommended)
- `include/widgetbox/item_model.hpp:137-138`
  `ItemKey parentOf(ItemKey item) const;`  `std::size_t indexOf(ItemKey item) const;`
  For an unknown key they return kRootItem and 0 (documented at :121; implementation at src/core/item_model.cpp:157-162).
- Proposal: return `std::optional<ItemKey>` and `std::optional<std::size_t>`, with nullopt for an unknown key and for kRootItem.
- Why: kRootItem is the real parent of every top-level item, and 0 is a real index, so a caller cannot tell "unknown" from "first top-level child". The sibling with the same name, `TreeView::parentOf` (tree_view.hpp:123), already returns `std::optional<ItemKey>`. `Widget::indexOf` (widget.hpp:233) returns npos for "not a child", never 0. The example's drop handler (examples/data_views/main.cpp:369,371) is exactly the code that hits this: it handles keys that a model change may have removed. Changing it after 1.0 either breaks compilation (if the type changes) or silently changes behaviour (if 0 becomes npos). Both need a 2.0.
- Cost: 9 external call sites (examples/data_views/main.cpp 2, tests/core/test_item_view_drag.cpp 2, tests/core/test_tree_view.cpp 5) plus 5 internal calls in src/core/item_model.cpp, which are all guarded by contains().

### 2. ItemView's protected subclass interface becomes frozen API without anyone deciding it should (recommended: decide, one line suffices)
- `include/widgetbox/item_view.hpp:419` `explicit ItemView(std::string_view itemType);` is protected, and about 45 protected members follow (:421-617). They are bookkeeping: `itemsRemoved` with two overloads, `shiftKeys`, `itemsReordered`, `dragKeysRemoved`, a non-const `draggedKeys()`, `rowsGeneration`, the static `setItem*` helpers, `DropPlace`/`DropSide`/`DropHit`, and the accessibility row and cell hooks.
- Proposal: pick one of two.
  - (a) Gate subclassing the way the sibling row types are gated: put a Passkey on the constructor (ViewItem item_view.hpp:53, TableHeader table_view.hpp:101, TableBody :216) and befriend the four built-in views.
  - (b) Keep subclassing, and add one line to the class comment: "the protected interface is for the built-in views; subclassing ItemView is not covered by the 1.0 compatibility promise".
- Why: today any user can derive a custom view, and tests/core/test_item_view_reorder.cpp:33 (`class KeyView : public wb::ItemView`) shows it works. After 1.0, every signature in that block, such as the `itemsRemoved(first, n, span, optional)` overload or `bindItem(ViewItem&, size_t)`, would need 2.0 to change. The README presents the views but never ItemView as an extension point (README.md:126-150), so (b) costs nothing.
- Cost: (a) touches 1 test subclass and 4 `friend` lines. (b) is one doc line.

### 3. DockArea, DockStack and DockFrame have public constructors, and DockArea has protected data (recommended, cheap)
- `include/widgetbox/dock.hpp:195` `DockStack();`, `dock.hpp:363` `DockFrame();`, and DockArea's implicit public default constructor (class at :273). `dock.hpp:315-316` `protected: DockSpace* space_ = nullptr; bool floating_ = false;`
- Proposal: give all three a Passkey constructor, with friends DockSpace and DockFrame, matching the "Only X can make one" convention (item_view.hpp:53, table_view.hpp:101 and :216, property_grid.hpp:216 and :354, plus the menu, toast, toolbar and text_edit Passkeys). Make `space_` and `floating_` private (DockSpace is already a friend at :319).
- Why: the class comments already say these are "Built and removed by its DockSpace; hosts never add pages to it directly" (:181) and "built and removed by its DockSpace" (:341). A host-made DockArea has a null space() and accepts nothing. Today `root.add<wb::DockStack>()` compiles and yields a broken widget, and anyone who derives from DockArea can write `space_`. Closing either after 1.0 breaks those users.
- Cost: 4 internal construction sites (src/core/dock_space.cpp:1079,1124; src/core/dock_frame.cpp:100,757), 0 in tests or examples.

### 4. `wb::property_class_detail` is published as API (recommended, cheap)
- `include/widgetbox/property_class.hpp:45` `namespace property_class_detail { toInt, typeOf, toValue, saturate, fromValue, checkIndex }`. It sits inside `@addtogroup editor`.
- Proposal: rename it to `wb::detail::property_class` (or put the helpers in `wb::detail`).
- Why: every other header uses `wb::detail` (widget.hpp, dock.hpp, skin.hpp, context.hpp and others). The Doxygen config excludes only `wb::detail` and `wb::*::detail` (docs/Doxyfile.in:20), so these six helpers show up in the published editor API reference as public functions. That makes them hard to call "internal" after 1.0.
- Cost: 1 header. No other file names the namespace.

### 5. ViewItem::selected() should be isSelected() (recommended, cheap)
- `include/widgetbox/item_view.hpp:63` `bool selected() const;` (the next line is `bool isCurrent() const;`)
- Proposal: rename it to `isSelected()`.
- Why: `Dropdown::selected()` (widgets.hpp:462) returns the selected index as an `int`, so the same name means "which one" on one widget and "whether" on the other. The house rule elsewhere is a bare adjective for a getter that has a setter (`enabled`/`setEnabled`, `closable`/`setClosable`, `expanded`/`setExpanded`) and `is` for a derived query (`isOpen`, `isFloating`, `isClean`, `isExpanded(key)`, `ItemView::isSelected(key)` at item_view.hpp:325, and `isCurrent()` on the line below). ViewItem has no setter for it.
- Cost: 13 test call sites (tests/core/test_item_view_input.cpp, tests/core/test_item_view_reorder.cpp), 0 in src or examples. A deprecated alias could keep the old name, but removing it would then wait for 2.0.

### 6. DockLocation::floatIndex is an `int` with -1 (optional, low value)
- `include/widgetbox/dock_layout.hpp:134` `int floatIndex = -1;  // -1: the main tree`
- Proposal: `std::optional<std::size_t> floatIndex{};` (nullopt means the main tree).
- Why: the same concept is `std::size_t floatIndex` in `dockFloatAt` (dock_layout.hpp:175) and an index into `std::vector floats`. Every user converts with `static_cast<std::size_t>` (src/core/dock_layout.cpp:866). The library otherwise uses optional for "none" (`findDockPanel` itself returns `std::optional<DockLocation>`, `TreeView::parentOf`, `sortColumn()`). It is not a footgun, so skip it if churn matters.
- Cost: about 15 sites (src/core/dock_space.cpp 4, src/core/dock_frame.cpp 2, src/core/dock_layout.cpp 2, tests 5). Many are `< 0` / `>= 0` tests, which would read `!loc->floatIndex` / `loc->floatIndex`.

---

## ADDITIVE-LATER

1. **`ChildProcess::kill(bool force)`** (process.hpp:240). This is a bool parameter on a pure virtual, and call sites read `kill(true)` (src/code/lsp_stdio.cpp:35, tests/sdl3/test_process.cpp ×3). An enum overload `virtual void kill(KillMode m) { kill(m == KillMode::Force); }` can be added without breaking implementers (3 overriders in tests, 1 in src/sdl3/process.cpp:101). The bool form stays until 2.0. Change it now instead if a 5-site edit is acceptable.
2. **`TreeView::expand(ItemKey, bool recursive = false)` and `collapse(...)`** (tree_view.hpp:101,105). A bool parameter. An overload that takes an options struct or enum can be added later.
3. **`DockParseError { int line; std::string message; bool warning; }`** (dock_layout.hpp:81-85). It is named "Error" but carries warnings, and it uses a `bool warning` where the sibling `ThemeDiagnostic` (theme_file.hpp:31-39) has `enum class Severity { Error, Warning }` plus file and column. A `severity` field and a `using DockDiagnostic = DockParseError` alias can be added. If the type is to be renamed or reshaped, now is cheaper: about 22 test sites in tests/core/test_dock_layout.cpp and test_dock_persist.cpp, 0 in examples.
4. **`KeyBinding::Priority` is an unscoped enum** (command.hpp:73). It is the only public non-bitmask unscoped enum (WidgetState is unscoped on purpose). `enum class Priority {...}; using enum Priority;` keeps `KeyBinding::Fallback` compiling, so the change can be made at any time.
5. **`CommandRegistry::bindKey` and `bindButton` handlers are `std::function<bool()>`** (command.hpp:246,252). The class comment says raw handlers "are also called for repeats" (:202), but a handler cannot tell a repeat from a press. Overloading on `std::function<bool(const KeyEvent&)>` is unambiguous for lambdas (the constructor is constrained on callability), so this is additive. This is the same shape as the loadFont problem, but it can be repaired additively.
6. **Fluent return types that are `void`.** `PropertyRow::setExpanded` (property_grid.hpp:238), `PropertyCategory::setExpanded` (:364), `TreeView::expand`/`collapse`/`toggle`, `Theme::setTokens`/`clearRules`/`assign` (theme.hpp:243,245,273; `rule`, `setAnimation` and `setPromptIcon` return Theme&), `UndoStack::setLimit`. Changing void to `X&` is source-compatible (the triage's own ruling at docs/superpowers/notes/2026-12-08-v1-triage.md:205).
7. **Missing fluent re-declarations.** `setScrollOffset` is not re-declared on ListView, TreeView, GridView or TableBody, so it returns ScrollArea&. DockStack lacks `setShoulderSwitching` (tab_bar.hpp:370). TableView lacks `setRowHeight`, `setDelegate`, `onScrolled`, `currentIndex`, `isSelected` and `setCurrent` (users go through `body()`). PropertyGrid has `setSearchVisible` but no `searchVisible()` getter.
8. **TableColumn has no stable identity.** `setSort(display index)`, `columnResized(size_t)`, `columnMoved(from, to)` and `sortChanged(size_t, SortOrder)` all use display indices, which change with `moveColumn`. A host that saves column widths or sorts has to track the moves itself. An `id` field at the end of TableColumn (table_view.hpp:46-54; adding it at the end is safe for designated initializers) and id-based lookups can be added.
9. **`ThemeTokens::palette` is an anonymous struct** (theme.hpp:58-61). Users cannot name its type, for example to write `Palette mix(const Palette&, ...)`. Giving it a name (`struct Palette {...} palette;`) is additive.
10. **The property callbacks cannot report.** `PropertyDesc::set` returns void (property.hpp:110), so a setter cannot refuse a value except by throwing. `PropertySet::endEdit(const PropertyEdit&, bool committed)` (:154) and `editEnded` (property_grid.hpp) pass `false` both for "cancelled, values restored" and for "ended by an undo or redo, nothing restored" (property_grid.hpp:93-97; internally `End::History`). Fields on PropertyMeta (a `validate`) and on PropertyEdit (an `ended` reason) can be added without touching the function types.
11. **`ListModel` has no `rowsMoved`** (item_model.hpp:38-41), while `TreeModel::childMoved` exists (:98). A list reorder is reported as a remove plus an insert, which drops the selection. A new Signal member is additive.
12. **`DockPanel::setCanClose(std::function<bool()>)`** (dock.hpp:115) gets no reason: a user close, a restore and an OS window close are all the same call (restore skips canClose). An overload taking a reason enum is additive.

---

## DOC

1. `dock.hpp:204` says "TabView's helpers and setters, returning this type." It re-declares only setTooltip, setCurrent, setPageInfo and onCurrentChanged. `setShoulderSwitching` (tab_bar.hpp:370) is missing, so either add it or say "some of".
2. `theme.hpp:117` and `:120-121` point readers to `detail::sanitize`, which the published docs exclude (Doxyfile.in:20). Either describe the cleaning rules in place (they are written out at skin.hpp:90-101) or point to skin.hpp.
3. `dock_layout.hpp:17-24`: the `@file` block comes after `@addtogroup editor @{`. The other headers in this slice put `@file` before the group (property.hpp:3, drag_drop.hpp:2). This is cosmetic, but Doxygen may attach the overview to the group.

---

## Other (one line each; not API grades)
- `PropertyValue`'s variant alternatives (property.hpp:54-55) freeze at 1.0: adding one breaks every exhaustive `std::visit`. `PropertyCustom` is the escape hatch, so this is acceptable, but it should be a conscious decision.
- `Icon` is defined in command.hpp (:35), and file_system.hpp includes command.hpp just for it (`// Icon`, :13). Moving it to icon.hpp later is safe as long as command.hpp keeps including it.
- `friend struct TestAccess;` plus test-only counters (`TreeStore::renumbered_` item_model.hpp:169, `TreeView::dropRowReads_` tree_view.hpp:336) sit in public headers. This is a library-wide pattern (widget.hpp, context.hpp, signal.hpp), not specific to this slice.
- `DockFrame::clampRect` (dock.hpp:378) is a public static helper used only by dock internals. It is harmless; keep it or make it private.

---

## Conventions observed (for cross-checking slices)
- **Fluent setters.** Widget setters return the declaring class&. Subclasses re-declare the base's setters and `on*` connectors inline to return their own type (ListView, TreeView, GridView and TableBody re-declare about 20 each; TableView forwards to its body). There is no CRTP. Non-widget models and services (UndoStack, Theme partly, TreeStore, StringListModel) use void setters. MemoryFileSystem and Command are fluent.
- **Getters.** A bare adjective when there is a setter (`enabled`, `closable`, `expanded`, `dragEnabled`, `readOnly`). `is`/`has`/`can` for derived queries (`isOpen`, `isFloating`, `isClean`, `isExpanded(key)`, `isSelected(key)`, `hasEditor`, `canUndo`). ViewItem::selected() breaks this (BREAK-NOW 5).
- **Signals.** Public `Signal<...>` members, mostly past tense (`activated`, `expanded`, `collapsed`, `closed`, `opened`, `triggered`, `removed`, `reloaded`, `dropped`, `finished`). `xChanged` for state (`selectionChanged`, `currentChanged`, `layoutChanged`, `activePanelChanged`, `sortChanged`, `cleanChanged`, `nameFractionChanged`). Pre-signals are `-ing` (`expanding`, `dragStarting`). `editBegun`/`editEnded` pairs, as in ColorPicker and NumberField. The outliers are `resultReady` and the model signals (`rowsInserted`, `childrenRemoved`, `childMoved`, `itemChanged`, `reset`). Each signal has a fluent `onX(fn)` connector on the widget.
- **"None" values.** `std::optional` dominates (`current()`, `keyOfIndex`, `sortColumn`, `dropIndicator`, `TreeView::parentOf`, `FileSystem::stat`). Sentinels remain where they predate it: `npos` for indices and tab indices (`DockDropSpot::tabIndex`, `TableColumn::modelColumn`), `kRootItem`, `UndoCommand::mergeId() == -1`, `DockLocation::floatIndex == -1`, and TreeStore's 0 and kRootItem (BREAK-NOW 1).
- **Ownership.** Models and file systems are held by `std::shared_ptr` (`setModel(shared_ptr<ListModel>)`, `setFileSystem(shared_ptr<FileSystem>)`, `FileDialog(shared_ptr<FileSystem>, ...)`) and read back as raw `ListModel*`. Observed services are raw pointers (`setUndoStack(UndoStack*)`, `setContextMenu(Menu*)`), relying on a `destroyed` signal. Widgets are owned by their parent (`add<T>()` returns `T&`). Internal-only widgets use a nested `Passkey` constructor. RAII handles (KeyBinding, UndoBinding, MacroGuard) are `[[nodiscard]]` and move-only, and `[[nodiscard]]` appears nowhere else.
- **Callbacks.** `std::function` fields in aggregates with `{}` initializers (ItemDelegate, DropHandler, DragOptions::finished, PropertyDesc, PropertyArray, PropertySet, ThemeParseOptions, ThemeFileOptions). Most take a struct (DragResult, DirectoryListing, FileDialogResult, ThemeFontRef), so they can grow. The exceptions taking bare arguments are `bindKey` `bool()`, `setCanClose` `bool()`, `endEdit` `(edit, bool)` and `TableColumn::less` `(size_t, size_t)`.
- **Option structs.** Aggregates with every field defaulted so designated initializers work (TableColumn, DragOptions, DockPlacement, PropertyMeta, FileDialogOptions, ThemeTokens, StylePatch, Selector, NineSlice, PartSkin, ProcessSpec). New fields must go at the end.
- **Units.** Seconds as `double` (`kTypeAheadSeconds`, `kDockRaiseDelay`, `setRefreshInterval`, `pollSeconds`, `kLongPressSeconds`). `float transitionSeconds`, and fps for flipbooks. Layout units for geometry. Texture pixels plus `density` for skins. Unix seconds as `int64` for file times.
- **Bit sets.** `std::uint8_t` with an `operator|` on the enum (WidgetState, DropAction), tested with `allowsAction`.
- **Errors.** Mixed: exceptions for misuse (`std::logic_error`, `std::invalid_argument`, `std::out_of_range`). `bool ok` plus a message (DirectoryListing). An out-param `std::string* error` (ProcessLauncher::start). `std::vector<DockParseError>*` (parseDockLayout, restoreLayout). A result struct with diagnostics (parseTheme).
