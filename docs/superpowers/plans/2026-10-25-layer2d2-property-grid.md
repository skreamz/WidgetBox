# WidgetBox Layer 2d-2: The Property Grid and Inspector Adapters Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** An inspector that grows with the engine: a `PropertyGrid` that draws a fitting editor for every property the host describes (name, type, getter and setter, metadata such as range, category and tooltip), edits several selected objects at once with a mixed-value display, shows nested objects and arrays with add, remove and reorder, turns each drag or typing session into one edit transaction (and one undo entry when given an `UndoStack`), accepts host editors for its own types (curves, gradients, asset references) and replacements for any built-in one, takes drops onto fields (an asset onto a reference), and comes with a small optional helper, `PropertyClass<T>`, that registers C++ types by hand. WidgetBox owns no reflection system.

**Architecture:**
- **Descriptors, not reflection.** The host hands the grid a `PropertySet`: a list of `PropertyDesc`s whose `get(object)` and `set(object, value)` are plain functions over an object index (the selection), plus optional `beginEdit`/`endEdit` hooks. Values travel as a `PropertyValue` (a `std::variant`). Nested objects and arrays are descriptors too (`children`, `PropertyArray`), read only when expanded.
- **Rows of real widgets.** The grid is a search field above a `ScrollArea` of category headers and `PropertyRow`s (a name column, then the editor), built from 2d-1's widgets (`NumberField` + `DragLabel`, `ColorButton`, `ComboBox`, `Checkbox::setIndeterminate`, `Dropdown`, `TextField`, `openFileDialog`). It is not virtualized: rows are created lazily per expanded node and arrays are paged, and `setProperties` reuses every row whose path, type and editor are unchanged, so focus, scroll and open popups survive a selection change.
- **One edit context per row.** Every editor, built-in or custom, talks to the grid only through its row's `PropertyEditorContext` (begin, preview, commit, cancel, apply), so transactions, multi-object writes, the undo entry and error handling live in one place.

**Tech Stack:** C++26 mode (common subset), CMake 4.4, Ninja, doctest 2.4.12, SDL 3.4.18. Compilers: GCC 16.2, Clang 23, NDK r30.

**Spec:** `docs/superpowers/specs/2026-10-24-layer2-editor-kit-design.md` (§2 goal 3 "An inspector that grows" (adapter-based descriptors, built-in editors, custom and replaced editors, an optional registration helper, no reflection), goal 6 "dragging an asset onto an inspector field"; §3 "A reflection system" (non-goal); §4 "forces an editor structure"; §6 "2d", "Undo" (`UndoStack` optional), "Inspector contract" (multi-object with mixed values; arrays, lists and nested objects with add, remove and reorder; edit transactions so one gesture is one undo entry); §8), under `docs/superpowers/specs/2026-10-21-widgetbox-design.md` (§7 Layer 2 "property inspector (adapter-based)", §6.4 lifetime, §6.7 theming). Scope inputs: the 2d items of `docs/superpowers/notes/2026-10-21-layer1a-followups.md` left by 2d-1 (the two UndoStack residuals; the shared disposition table is in 2d-1's plan). **Depends on** `2026-10-25-layer2d-editing-widgets.md` (2d-1), merged into main; its Decisions and Global Constraints apply here unchanged.

## Global Constraints

- Everything in 2d-1's Global Constraints, verbatim: the C++26 subset and the iOS 15 bans (no `std::filesystem`, `std::format`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `expected`), MIT and no new dependency, no OS calls in core (only `src/sdl3/` touches SDL), ASCII public headers (`\u` escapes in `.cpp`), `-Werror`, single-threaded UI with safe removal from any handler, doctest with no `;` in test names, layout units, counted (not timed) performance tests, no enumerator named `None` (this plan: `PropertyType::Bool` .. `Custom`, `PropertyEdit::Kind::Value`), the three-place theme rules (`src/core/themes_builtin.cpp`, `examples/theme_switcher/themes/widgets.wbtheme`, `kBuiltinTriples` in `tests/core/test_theme_file_examples.cpp`, in the same task), the layout rule (`measureCached`/`arrangeCached`; `measure` and `arrange` run no user code: rows are built, rebuilt and read (getters are user code) only from public calls, handlers, timers and `afterLayout()`), signals only from handlers or `afterLayout()`, fluent `onX` helpers re-declared on subclasses, `widgetbox::core` as the target, the numbers rule (`number_detail.hpp`, never locale-dependent conversions), the builds and filters (confirm each `cmake --build` exited 0 before trusting ctest; `-sf="..."`; SDL `-R sdl3`).
- **Android:** only through `cmake -DJOB=android -P tools/ci/run.cmake` or `tools/mobile/android_smoke.sh` (port 5580). Never a bare `adb`; never emulator-5554, emulator-5556 or device 3B15AB00E3K00000. Never push.
- **Host code is user code.** Getters, setters, `children`, `PropertyArray` calls, `beginEdit`/`endEdit`, `acceptDrop` and custom editor factories may throw, re-enter the grid or remove it; every call site is inside a dispatch scope and checks the grid is still alive afterwards (the 2b-1 `Watch` pattern).

## Review Focus

1. **Host callbacks that misbehave** (a getter that throws, a setter that throws mid-scrub, a setter that changes the structure (removes the property, resizes the array), a `beginEdit` handler that calls `setProperties`, an `endEdit` handler that removes the grid). The grid never crashes, an open edit ends exactly once (restored when it failed), a throwing getter shows its message in the row, and the exception reaches the host after the grid is consistent. Tests: Task 2, "a throwing getter shows its message and the next refresh recovers", "a setter that throws mid-scrub cancels the edit and rethrows", "setProperties from beginEdit commits the open edit and rebuilds", "removing the grid from endEdit is safe"; Task 4, "a setter that resizes an array rebuilds its rows".
2. **Multi-object edge cases** (0 objects, 1000 objects, NaN in one object, an enum value not among the items, arrays of different sizes, a vector whose X differs but Y agrees, flags that differ per bit). Mixed shows exactly where values differ, NaN equals NaN for this purpose, an edit of one component or one bit leaves the others per object. Tests: Task 2, "an empty set shows nothing and a set of zero objects shows rows read-only"; Task 2, "NaN in every object is not mixed"; Task 3, "a vector edit changes only that component on every object", "a flag toggle changes only that bit on every object", "an enum value outside the items shows its number"; Task 4, "arrays of different sizes show their size as mixed and hide the elements".
3. **Large and deep data** (500 properties, an array of 100 000 elements, nesting to the depth limit, an object whose children include itself). Building and refreshing stay bounded, arrays page, recursion stops at `kMaxDepth`. Tests: Task 2, "five hundred properties build and refresh with a bounded number of getter calls"; Task 4, "an array of 100000 elements shows its first page and reads no more", "an object that contains itself stops at the depth limit".
4. **Undo across gestures and rebuilds** (one scrub is one entry, a cancelled scrub is none, undo while a field is focused, undo after `setProperties` switched objects, undo after the grid is destroyed, the stack destroyed before the grid). Tests: Task 5, "a scrub is one undo entry and Escape makes none", "undo after the grid switched objects writes the original objects", "an undo while an edit is open ends the edit without an entry", "undo after the grid is destroyed still writes the values", "a destroyed stack is dropped by the grid".
5. **Focus, scroll and expansion through refresh and rebuild** (an interval refresh while typing, `setProperties` for another object of the same type, a search filter typed and cleared, an array element inserted above an expanded one). The focused editor keeps focus and its uncommitted text, the scroll offset stays, expansion follows paths and elements. Tests: Task 2, "refresh skips the editor being edited", "setProperties for objects of the same type reuses every row", "a filter shows matching rows with their ancestors and clearing it restores the expansion"; Task 4, "element expansion follows elements through insert, remove and move".

---

## Decisions

- **The model** (`property.hpp`; design §2 goal 3).
  - `enum class PropertyType { Bool, Int, Float, String, Enum, Flags, Color, Vector, Path, Object, Array, Custom };`
  - `struct PropertyVector { std::array<double, 4> v{}; std::uint8_t size = 0; };` (2 to 4 components)
  - `using PropertyValue = std::variant<std::monostate, bool, std::int64_t, double, std::string, ColorF, PropertyVector, std::any>;` Bool: bool; Int, Enum and Flags: `std::int64_t`; Float: double; String and Path: `std::string`; Color: `ColorF`; Vector: `PropertyVector`; Custom: `std::any`; Object and Array have no value (monostate). A value of the wrong alternative from a getter shows as an error in the row (Task 2); to a setter the grid only passes its type's alternative.
  - `PropertyMeta` (every field defaulted): `category`, `tooltip`, `readOnly`; numbers: `minimum`/`maximum` (±infinity), `step`, `dragSpeed` (0: NumberField's rule), `decimals` (3), `integer`-ness comes from the type; `enumItems` (`EnumItem { std::string name; std::int64_t value; }`, also the bits of Flags); `suggestions` (String: a ComboBox); `fileFilters` and `pathMode` (Path); `alpha` (true) and `hdr` (false) (Color); `componentLabels` (Vector, default "X", "Y", "Z", "W"); `defaultValue` (enables "Reset to Default"); `equals` (Custom values' comparison; without it several objects always show mixed); `acceptDrop` (`std::function<std::optional<PropertyValue>(const DragEvent&)>`: the field takes drags it answers a value for).
  - `PropertyDesc`: `id` (unique among its siblings; the path segment), `label` (empty: `nicifyPropertyName(id)`: camelCase and snake_case split into capitalised words, a leading `m_` dropped: "castShadows" and "m_cast_shadows" → "Cast Shadows"), `type`, `editor` (an editor key; empty: the type's built-in), `meta`, `get` (`std::function<PropertyValue(std::size_t object)>`), `set` (`std::function<void(std::size_t object, const PropertyValue&)>`; empty: read-only), `children` (Object: `std::function<std::vector<PropertyDesc>()>`, one list for every object, their getters taking the object index), `array` (`std::shared_ptr<const PropertyArray>`).
  - `PropertyArray`: `size(object)`, `element(index)` (the descriptor of element `index`; its getter and setter take the object; its `id` is replaced by the decimal index), and optional `insert(object, index)` (a default element), `remove(object, index)`, `move(object, from, to)` (empty: that operation is not offered), `save(object)` → `std::any` and `restore(object, const std::any&)` (whole-array snapshots, so structural edits can be undone).
  - `PropertySet`: `objects` (the selection size), `properties`, and optional `beginEdit(const PropertyEdit&)` and `endEdit(const PropertyEdit&, bool committed)`. `PropertyEdit { enum class Kind { Value, Insert, Remove, Move }; Kind kind; std::vector<std::string> path; std::string label; }` (label: "Edit Rotation", "Add Tags Element", "Remove Tags Element", "Move Tags Element", "Drop on Mesh", "Reset Rotation", "Paste Rotation"). A set with 0 objects shows its rows read-only with empty values.
  - Text forms (Copy and Paste in the row menu, and tests): `std::string propertyValueToText(const PropertyDesc&, const PropertyValue&)` and `std::optional<PropertyValue> propertyValueFromText(const PropertyDesc&, std::string_view)`: Bool `true`/`false`; Int a decimal integer (Paste: an integral `parseDecimal` within ±2^53); Float `formatDecimal(v, 9)` (fewer decimals where |v| * 10^9 would pass 2^53, 2d-1 P7); String and Path the text; Enum the item's name (Paste: a name or a number); Flags item names joined by `|` (`0` for none); Color `formatHexColor(c, alpha)`, or `(r, g, b, a)` with 4 decimals when HDR; Vector `(x, y, z)` with `formatDecimal(v, 6)`; Object, Array and Custom have none (Copy is disabled, Paste refuses).
  - `bool propertyValuesEqual(const PropertyDesc&, const PropertyValue&, const PropertyValue&)`: same alternative and equal value; doubles (and vector components) equal when both are NaN; Custom only through `meta.equals`.
- **Mixed values.** With several objects a row is mixed when any object's value differs from object 0's (`propertyValuesEqual`); a Vector is mixed per component and a Flags value per bit. Mixed editors: NumberField `setMixed(true)` (the dash), Checkbox `setIndeterminate(true)`, ColorButton `setMixed(true)`, Dropdown with nothing selected and the placeholder "—", TextField and ComboBox with empty text and the placeholder "—", Flags items indeterminate per bit, an array's element count "— elements".
- **Edits** (design "edit transactions"). Every editor drives its row's `PropertyEditorContext`: `begin()` (when no edit is open: snapshots every object's value, calls `beginEdit`, emits the grid's `editBegun`), `preview(v)` (begins when needed, then `set(object, v)` for every object), `previewEach(fn)` (`set(object, fn(before[object], object))` for every object: a vector component or a flag bit applied per object), `commit()` (`endEdit(edit, true)`, the undo entry, `editEnded(edit, true)`), `cancel()` (restores the snapshots, `endEdit(edit, false)`, `editEnded(edit, false)`), `apply(v)` (begin, preview, commit). Built-in editors map their sessions onto it: NumberField and ColorButton sessions one to one; a TextField commits on Enter, Tab-away and blur (`apply`) and reverts on Escape; Checkbox, Dropdown and ComboBox commits are `apply`. At most one edit is open per grid; `begin` on another row first commits the open one. After a commit the row reads its values back (setters may clamp). What 2d-1 guarantees for this (its preflight rulings P10-P15, P21, P22): a mixed NumberField commits any typed value that evaluates, even one equal to object 0's, and an empty entry keeps it mixed; a scrub by the row's DragLabel begins only past `kDragThreshold`, and Escape ends it uncommitted; a throwing setter leaves the field's session open, and the release ends it once; `NumberField::setValue` and `ComboBox::setText` from `refresh` keep a typed entry in progress or reset the ComboBox's commit baseline, so neither emits; a ColorButton closed without a change opens no session, and Escape inside its popup cancels the whole colour edit.
  - Errors: a setter that throws ends the edit with `cancel()` (restore errors swallowed), refreshes the row, then rethrows (it propagates from the handler, as any handler's error). A getter that throws (or answers the wrong alternative) shows "Error: <what>" in the value column (a Label tagged `property-error`) until a later read succeeds.
  - Re-entrancy: `setProperties`, `rebuild` or a structural edit while an edit is open first commits it (the rest of a still-running gesture becomes a second edit); removing the grid from any hook is safe (no further hook runs).
- **The grid** (`property_grid.hpp`). A `PropertyGrid` is a vertical stack of an optional search `TextField` (placeholder "Search", `setSearchVisible`, default true) and a `ScrollArea` holding the rows. Categories (`meta.category`, in first-appearance order; empty: above every header, no header) show as collapsible `PropertyCategory` headers (`setCategoriesShown(false)`: one flat list in declaration order). Each `PropertyRow` is the name (a `Label`, or a `DragLabel` scrubbing the row's NumberField for Int and Float, indented by `kIndent` 12 per depth plus a 12-unit arrow for Object and Array rows) in the name column, then the editor. The name column is `nameFraction()` of the grid's width (default 0.4, clamped to [0.15, 0.85], never under 60 units); dragging the boundary within `kDividerZone` 3 of it in any row (cursor `ResizeH`) changes it and emits `nameFractionChanged`; a double click there resets 0.4. A row's tooltip is `meta.tooltip`. Read-only rows (no setter, `meta.readOnly`, the grid's `setReadOnly(true)`, or 0 objects) disable their editor.
  - Expansion is remembered by path (categories by name), across `setProperties`; Object and Array rows and category headers are Tab stops whose Left/Right collapse and expand and Enter/Space toggle; a click on the arrow toggles.
  - Children are read (`children()`, `PropertyArray::size` and `element`) only when a row is expanded, or while a search filter needs them; rows deeper than `kMaxDepth` 32 are not expandable and show "…".
  - Search: a non-empty filter (ASCII case-insensitive substring of labels) shows the matching rows with their ancestors, expanded for the filter only (the stored expansion is untouched and returns when the filter clears); categories with no match hide; arrays are searched through their first page.
  - `setProperties(set)` reconciles: a row whose path, type and editor key are unchanged keeps its widgets (the factory's `refresh` runs), others are created or removed, so focus, the scroll offset and an open popup survive a selection change between objects of the same type. `refresh()` re-reads every shown row's values (not the row whose edit is open); `rebuild()` also re-reads children and array sizes. `setRefreshInterval(s)` (0, the default: off) refreshes on a repeating Context timer, cancelled with the grid.
  - The row menu (one Menu per grid, Dropdown's lifetime pattern, filled per row in `aboutToOpen`): "Copy", "Paste" (disabled without a text form or a parsable clipboard), "Reset to Default" (with `meta.defaultValue`), and on array elements "Insert Element Above", "Remove Element", "Move Up", "Move Down" (each present when its `PropertyArray` operation is), on arrays "Add Element".
- **Built-in editors and keys** (design "draws a fitting editor for each built-in type"): `"bool"` Checkbox; `"int"` NumberField (`setInteger(true)`, the meta's range, step, drag speed); `"float"` NumberField (decimals from the meta); `"string"` TextField, or a ComboBox of `meta.suggestions` when given; `"enum"` Dropdown of the item names; `"flags"` a Button showing the set items' names joined by ", " ("(none)" for 0) that opens a Popup of Checkboxes, one per item, each an `apply` through `previewEach` of its bit; `"color"` ColorButton (`alpha`, `hdr`); `"vector"` a Row of 2 to 4 NumberFields with the component labels as prefixes, each component's session a `previewEach` of that component; `"path"` a TextField and a "…" Button that opens `openFileDialog` on the grid's `fileSystem()` (`meta.pathMode`, `meta.fileFilters`, starting in the value's folder; hidden without a file system) and `apply`s the chosen path. Object and Array rows have no value editor by default; their `editor` key puts one in the value column, above their children. A Custom row needs an `editor` key; without a registered factory it shows "No editor for '<key>'" (a Label tagged `property-note`).
- **Custom editors** (design "register a custom editor … and replace any built-in one"). `struct PropertyEditorFactory { std::function<Widget&(Widget& parent, PropertyEditorContext& ctx)> create; std::function<void(Widget& editor, PropertyEditorContext& ctx)> refresh{}; };` `PropertyGrid::setEditor(key, factory)` adds a key or replaces a built-in one (an empty `create` removes a custom key and restores a built-in one); rows built afterwards use it (`rebuild()` applies it to existing rows). `create` adds the editor under `parent` (`parent.add<T>(...)`) and returns it; `refresh` updates it from `ctx` after values changed outside the edit. The context lives as long as its row; an editor may keep a reference to it until the editor is destroyed. A future multi-line string editor (2e's `TextEdit`) registers under `"string"` or a custom key: the hook 2d leaves for 2e.
- **Drops onto fields** (design §2 goal 6). A row whose `meta.acceptDrop` answers a value for a drag is a drop target: it accepts `Link` when the drag allows it, else `Copy`, tags itself `drop` while it does, and on the drop `apply`s the value (edit label "Drop on <label>"). Element rows of an array with `move` are also drag sources (their `grip` part, 2b-2 drag session, format `kPropertyElementFormat` "widgetbox/property-element") and targets between elements of the same array (an insertion line, part `insert`): a drop moves the element (one Move edit).
- **Arrays and nested objects** (design "arrays, lists and nested objects, with add, remove and reorder"). An Array row's value column shows "N elements" (a Label tagged `property-note`; "— elements" when the objects' sizes differ) and a "+" Button (with `insert`) that appends one element to every object. Element rows (label: the element descriptor's label, else "Element k") show only while every object has the same size; otherwise one note row reads "Arrays differ in size". Elements are shown in pages of `kArrayPage` 100 ("Show 100 more" adds a page). A structural edit (Insert, Remove, Move) runs the operation on every object between `beginEdit` and `endEdit`, then rebuilds that array's rows; the expansion of element rows follows their elements (indices shift with inserts and removes, swap with moves). Object rows show their `children()` indented below them.
- **Undo** (design §6 "Undo"). `PropertyGrid::setUndoStack(UndoStack*)` (null: none). Each committed edit pushes one `UndoCommand` labelled with the edit's label: a value edit holds every object's before and after value and the property's setter; a structural edit holds every object's `save()` snapshots before and after and `restore` (without `save`/`restore` a structural edit pushes nothing; the host's `endEdit` may push its own). The command's first `redo()` (run by `push`) does nothing (the edit is applied); later `undo()`/`redo()` write the values (all objects) and then `refresh()` (or `rebuild()` for structure) the grid when it is alive and still shows that property (a weak token). A cancelled edit pushes nothing. When the stack changes while an edit is open (an undo or redo from a shortcut mid-gesture), the grid ends the edit without restoring and without an entry, then refreshes (the history wins). `UndoStack` gains a public `Signal<> destroyed` (emitted first in its destructor), through which the grid drops a dying stack. The two 2a-1 residuals (notes) are fixed here: a command removed from its registry gets its bind-time label back, and `~State` releases Undo and Redo each in its own try.
- **PropertyClass<T>** (`property_class.hpp`; design "a small optional helper registers C++ types by hand"). Header-only. `field(id, &T::member, meta, label)` maps member types: `bool` → Bool; integral types → Int; floating point → Float; `std::string` → String; `Color` and `ColorF` → Color; `Vec2` → Vector of 2; enumerations → Enum when `meta.enumItems` is given, else Int (values through `std::int64_t`). `property(id, type, getter, setter, meta, label)` takes `PropertyValue(const T&)` and `void(T&, const PropertyValue&)` for anything else (a Vec3 of the host's, a computed value). `object(id, &T::member, PropertyClass<S>, ...)` nests; `array(id, &T::member, ...)` over a `std::vector<E>` of a field type, or with a `PropertyClass<E>` for vectors of objects, supplies `insert` (a value-initialised `E`), `remove`, `move`, `save` and `restore` (copies of the vector). `editor(key)` sets the editor key of the property added last. `bind(std::vector<T*>)` returns a `PropertySet` whose functions hold the pointers (the objects must outlive the set; documented).
- **Packaging.** Core, as 2d-1 ruled (`widgetbox::editor` is retired).
- **Out of scope, recorded:** a reflection system (design non-goal); virtualized rows (rows are lazy and arrays paged; a grid of thousands of expanded rows is the host's to page or filter); prefab-style overrides and per-property "modified" markers (host editors and tags can add them); undo for structural edits without `save`/`restore`; copy and paste of whole objects or arrays.

---

## File Structure

```
include/widgetbox/property.hpp        (new) PropertyType, PropertyVector, PropertyValue, EnumItem, PropertyMeta,
                                      PropertyArray, PropertyDesc, PropertyEdit, PropertySet, nicifyPropertyName,
                                      propertyValueToText, propertyValueFromText, propertyValuesEqual
include/widgetbox/property_grid.hpp   (new) kPropertyElementFormat, PropertyEditorContext, PropertyEditorFactory,
                                      PropertyRow, PropertyCategory, PropertyGrid
include/widgetbox/property_class.hpp  (new) PropertyClass<T>
include/widgetbox/widget.hpp          Role additions
include/widgetbox/undo.hpp            UndoStack::destroyed
include/widgetbox/widgetbox.hpp       includes the new headers
src/core/property.cpp, property_grid.cpp, property_editors.cpp, property_arrays.cpp (new)
src/core/undo.cpp, themes_builtin.cpp
CMakeLists.txt (library sources are listed; tests are globbed)
tests/core/test_property.cpp, test_property_grid.cpp, test_property_editors.cpp, test_property_arrays.cpp,
  test_property_undo.cpp, test_property_class.cpp (new); test_undo.cpp, test_theme_file_examples.cpp
examples/editor_shell/main.cpp, examples/CMakeLists.txt, examples/theme_switcher/themes/widgets.wbtheme
README.md, docs/guides/theming.md, docs/guides/inspector.md (new), docs/guides/editing-widgets.md,
  docs/superpowers/notes/2026-10-21-layer1a-followups.md
```

---

### Task 1: The property model and its text forms

**Files:**
- Create: `include/widgetbox/property.hpp`, `src/core/property.cpp`, `tests/core/test_property.cpp`
- Modify: `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: 2d-1 (`ColorF`, `parseHexColor`, `formatHexColor`, `FileFilter`, `FileDialogMode`, `number_detail.hpp`'s `parseDecimal`, `formatDecimal`), `DragEvent`.
- Produces (property.hpp): the types and functions of Decisions "The model": `enum class PropertyType`, `struct PropertyVector`, `using PropertyValue`, `struct EnumItem`, `struct PropertyMeta`, `struct PropertyArray`, `struct PropertyDesc`, `struct PropertyEdit`, `struct PropertySet`; `std::string nicifyPropertyName(std::string_view id);` `std::string propertyValueToText(const PropertyDesc& d, const PropertyValue& v);` `std::optional<PropertyValue> propertyValueFromText(const PropertyDesc& d, std::string_view text);` `bool propertyValuesEqual(const PropertyDesc& d, const PropertyValue& a, const PropertyValue& b);`.

- [ ] **Step 1: Write the failing tests** (`test_property.cpp`):
  - "nicifyPropertyName splits camel and snake case and drops m_" (`"castShadows"`, `"m_cast_shadows"` → `"Cast Shadows"`; `"HDRColor"` → `"HDR Color"`; `"x"` → `"X"`).
  - "text forms round-trip every built-in type" (Bool, Int -42, Float 0.1 (`"0.1"`), String with spaces, Enum by name, Flags `"Static|Occluder"`, Color `"#336699CC"`, HDR Color `"(4.0000, 2.0000, 1.0000, 1.0000)"`, Vector `"(1, 2.5, -3)"`, Path).
  - "Paste refuses text of the wrong form" (`"maybe"` for Bool, `"1.5"` for Int, `"(1, 2)"` for a 3-vector, `"#12"` for Color, any text for Object and Custom).
  - "Enum Paste accepts a name or a number and Flags Paste accepts names joined by bars".
  - "propertyValuesEqual treats NaN as equal and compares Custom values only through equals" (two `std::any` of 1 without `equals`: false; with `equals`: true).
  - "a PropertyValue built from an int literal is an Int" (`PropertyValue v = std::int64_t{5}`; `std::holds_alternative<std::int64_t>`; documented in the header).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `widgetbox/property.hpp`.
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_property.cpp,*test_number.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_property.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): the property model: descriptors, values, metadata and their text forms`

---

### Task 2: PropertyGrid: rows, categories, edits, the leaf editors and errors

**Files:**
- Create: `include/widgetbox/property_grid.hpp`, `src/core/property_grid.cpp`, `src/core/property_editors.cpp`, `tests/core/test_property_grid.cpp`
- Modify: `include/widgetbox/widget.hpp` (Role), `src/core/themes_builtin.cpp`, `widgets.wbtheme`, `test_theme_file_examples.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Task 1; 2d-1 (`NumberField` sessions, mixed commits, `setValue` keeping a typed entry, `DragLabel` (Escape cancels its scrub), `Checkbox::setIndeterminate`, `TextField`, `ComboBox::committed` and its `setText` baseline), `ScrollArea`, `Column`, `Menu` (`aboutToOpen`, `addAction`), `Widget::setContextMenu`, `Context::addTimer`, the platform clipboard (`setClipboardText`/`clipboardText`).
- Produces (widget.hpp): `Role` appends `PropertyGrid, PropertyRow, PropertyCategory` after `DockFrame`.
- Produces (property_grid.hpp):
  - `class PropertyEditorContext` (non-copyable, owned by its row): `const PropertyDesc& desc() const`, `const std::vector<std::string>& path() const`, `std::size_t objectCount() const`, `PropertyValue value(std::size_t object = 0) const` (monostate when the getter threw), `bool mixed() const`, `bool readOnly() const`, `void begin()`, `void preview(const PropertyValue&)`, `void previewEach(const std::function<PropertyValue(const PropertyValue& before, std::size_t object)>& fn)`, `void commit()`, `void cancel()`, `void apply(const PropertyValue&)`, `bool editing() const`, `PropertyGrid& grid() const`; per Decisions "Edits".
  - `struct PropertyEditorFactory` (Decisions "Custom editors"; the registry itself is Task 3).
  - `class PropertyRow : public Widget` (built only by the grid, a Passkey as ViewItem's): `const std::vector<std::string>& path() const`, `const PropertyDesc& desc() const`, `std::size_t depth() const`, `Widget* editor() const`, `Label* nameLabel() const` (a `DragLabel` for Int and Float), `PropertyEditorContext& context()`, `bool expandable() const`, `bool expanded() const`, `void setExpanded(bool)`; typeName `"PropertyRow"`, `Role::PropertyRow`, focusable only when expandable, `styleParts()` `{"arrow", "grip", "insert"}`.
  - `class PropertyCategory : public Widget`: `const std::string& name() const`, `bool expanded() const`, `void setExpanded(bool)`; typeName `"PropertyCategory"`, `Role::PropertyCategory`, focusable, `styleParts()` `{"arrow"}`.
  - `class PropertyGrid : public Widget`: `PropertyGrid();` `~PropertyGrid() override;` `PropertyGrid& setProperties(PropertySet set)`, `const PropertySet& properties() const`, `void refresh()`, `void rebuild()`, `PropertyGrid& setRefreshInterval(double seconds)`, `PropertyGrid& setReadOnly(bool)`, `bool readOnly() const`, `PropertyGrid& setNameFraction(float)`, `float nameFraction() const`, `PropertyGrid& setCategoriesShown(bool)`, `PropertyGrid& setSearchVisible(bool)`, `PropertyGrid& setFilterText(std::string)`, `const std::string& filterText() const`, `PropertyRow* rowFor(std::span<const std::string> path) const` (a built, shown row, else null), `PropertyCategory* category(std::string_view name) const`, `bool editing() const`, `ScrollArea& scrollArea()`; `Signal<const PropertyEdit&> editBegun; Signal<const PropertyEdit&, bool> editEnded; Signal<float> nameFractionChanged;` with `onEditBegun`, `onEditEnded`, `onNameFractionChanged`; `setTooltip` re-declared; `static constexpr float kIndent = 12, kDividerZone = 3, kMinNameWidth = 60; static constexpr int kMaxDepth = 32;` typeName `"PropertyGrid"`, `Role::PropertyGrid`. This task builds the `"bool"`, `"int"`, `"float"` and `"string"` editors (Decisions "Built-in editors"); the others show "No editor for '<key>'" until Task 3.
- Built-in rules (and widgets.wbtheme, triples `{"PropertyGrid", "", ""}`, `{"PropertyCategory", "", ""}`, `{"PropertyCategory", "", "arrow"}`, `{"PropertyRow", "", ""}`, `{"PropertyRow", "", "arrow"}`, `{"PropertyRow", "", "grip"}`, `{"PropertyRow", "", "insert"}`, `{"Label", "property-error", ""}`, `{"Label", "property-note", ""}`):
  - `PropertyGrid {background transparent}`
  - `PropertyCategory {background surfaceRaised, foreground text, padding {itemPadX, itemPadY, itemPadX, itemPadY}, focusRing {focusRing, 2, -2}}`; `PropertyCategory:hover {backgroundMix hoverMix}`; `PropertyCategory::arrow {foreground textMuted}`
  - `PropertyRow {background transparent, padding {itemPadX, 2, itemPadX, 2}, focusRing {focusRing, 1, -1}}`; `PropertyRow::arrow {foreground textMuted}`; `PropertyRow::grip {foreground textMuted}`; `PropertyRow::insert {background primary}` (a 2-unit line)
  - `Label.property-error {foreground danger}`; `Label.property-note {foreground textMuted}`

- [ ] **Step 1: Write the failing tests** (`test_property_grid.cpp`; window 600 x 800, MonoTestFont; a `Thing { bool active; std::int64_t count; double speed; std::string name; }` and hand-written descriptors over a `std::vector<Thing>`):
  - "rows show each property with its editor under its category" (categories "General" then "Motion" in first-appearance order; `rowFor({"speed"})->editor()` is a `NumberField`, `nameLabel()` a `DragLabel` reading "Speed").
  - "scrubbing a float's label is one edit through begin and end" (`beginEdit` once, `set` per Move, `endEdit(true)` once, `editBegun`/`editEnded(_, true)` once; the label `"Edit Speed"`).
  - "Escape during a scrub restores every object and ends the edit uncommitted".
  - "typing a string commits on Enter and Escape reverts" (`set` once with the new text for each object).
  - "a mixed float shows the dash and typing sets every object" (two Things with speeds 1 and 2).
  - "a mixed bool shows indeterminate and a click sets every object true".
  - "NaN in every object is not mixed".
  - "an empty set shows nothing and a set of zero objects shows rows read-only".
  - "read-only properties disable their editors" (no setter; `meta.readOnly`; `setReadOnly(true)`).
  - "the name column follows nameFraction and its divider drags" (the name column is 0.4 of the rows' width; a drag at the boundary by a tenth of that width → 0.5, `nameFractionChanged(0.5)` once; a drag far left stops at 60 units; a double click there resets 0.4).
  - "a category collapses and remembers it across setProperties".
  - "a filter shows matching rows with their ancestors and clearing it restores the expansion" (filter "spe": only Speed and its category; cleared: the collapsed category is collapsed again).
  - "setProperties for objects of the same type reuses every row" (counted: no row or editor `destroyed`; a focused editor keeps focus; the scroll offset unchanged).
  - "refresh skips the editor being edited" (typing in Name, an interval refresh with the host's value changed: the typed text stays; after Enter the host's setter got the typed text).
  - "a throwing getter shows its message and the next refresh recovers" (the value column shows `"Error: boom"` in a `property-error` Label; after the getter is fixed and `refresh()`, the editor is back).
  - "a setter that throws mid-scrub cancels the edit and rethrows" (`CHECK_THROWS` from `ctx.update`; objects restored; `endEdit(false)` once; the grid usable after).
  - "setProperties from beginEdit commits the open edit and rebuilds".
  - "removing the grid from endEdit is safe" (ASan; CHECK the parent has no children after `update(0)`).
  - "Copy and Paste in the row menu use the text forms" (Copy on Speed 2.5 puts `"2.5"` on FakePlatform's clipboard; Paste of `"7"` sets 7 as one edit labelled `"Paste Speed"`; Reset to Default with `defaultValue` 1 sets 1).
  - "a row's tooltip is the meta tooltip".
  - "five hundred properties build and refresh with a bounded number of getter calls" (counted: building calls each getter at most twice per object; `refresh()` exactly once per object per shown row).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `widgetbox/property_grid.hpp`.
- [ ] **Step 3: Implement** as specified, plus the rules in all three places.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_property_grid.cpp,*test_property.cpp,*test_number_field.cpp,*test_theme_file_examples.cpp,*test_hostile_macros.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_property_grid.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): PropertyGrid with categories, search, edit transactions, mixed values and the leaf editors`

---

### Task 3: Enum, flags, colour, vector and path editors; custom editors; drops onto fields

**Files:**
- Create: `tests/core/test_property_editors.cpp`
- Modify: `include/widgetbox/property_grid.hpp`, `src/core/property_grid.cpp`, `src/core/property_editors.cpp`

**Interfaces:**
- Consumes: Task 2 (`PropertyEditorContext`, rows), 2d-1 (`Dropdown`, `ColorButton` sessions (none when closed unchanged; Escape cancels, a click outside commits, through `Popup::dismissByKey`) and `setMixed`, `NumberField::setPrefix`/`setMixed`, `Checkbox::setIndeterminate`, `ComboBox`, `openFileDialog`, `FileSystem`, `parentPath`), `Popup`, `Widget::setDropHandler` or the drop hooks, `DropAction`, `allowsAction`.
- Produces (property_grid.hpp): `PropertyGrid& PropertyGrid::setEditor(std::string key, PropertyEditorFactory factory);` `bool hasEditor(std::string_view key) const;` `PropertyGrid& setFileSystem(std::shared_ptr<FileSystem> fs);` `const std::shared_ptr<FileSystem>& fileSystem() const;` the `"enum"`, `"flags"`, `"color"`, `"vector"` and `"path"` editors and the ComboBox form of `"string"`; drops per Decisions "Drops onto fields"; the row tag `drop` while a drag it accepts is over it.
- Built-in rule (and widgets.wbtheme, triple `{"PropertyRow", "drop", ""}`): `PropertyRow.drop {background highlight}`.

- [ ] **Step 1: Write the failing tests** (`test_property_editors.cpp`):
  - "an enum shows its item names and choosing one sets its value" (items Default 0, Enemy 8, Player 9: choosing Player sets 9).
  - "an enum value outside the items shows its number" (value 7: the Dropdown's placeholder `"(7)"`, nothing selected).
  - "a flag toggle changes only that bit on every object" (objects 0b001 and 0b100; toggling bit 0b010 on: 0b011 and 0b110; the item for bit 0b001 shows indeterminate).
  - "a vector edit changes only that component on every object" (positions (1, 2, 3) and (4, 2, 6): Y shows 2, X and Z mixed; typing 9 into X: (9, 2, 3) and (9, 2, 6)).
  - "a colour edit through the ColorButton is one edit and Escape restores".
  - "a string with suggestions uses a ComboBox and its choice commits".
  - "the path editor's button opens a file dialog and the chosen path is applied" (a MemoryFileSystem; the dialog starts in the value's folder; accepting sets the path as one edit; without a file system the button is hidden).
  - "a custom editor key builds the host's widget and refresh updates it" (a "curve" factory; `create` once per row; `refresh` after `grid.refresh()` with a changed value).
  - "setEditor replaces a built-in editor and an empty factory restores it" (a replaced "float" builds a Slider; restored: a NumberField after `rebuild()`).
  - "a Custom property without a factory shows the no-editor note".
  - "a drag the field accepts tags the row and dropping applies the value" (`acceptDrop` answers a path for text drags of format `"editor/asset"`: over: tag `drop`, action `Link`; drop: set once, label `"Drop on Mesh"`; a drag of another format is refused and leaves no tag).
  - "removing the grid from a custom editor's create is safe" (ASan).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `PropertyGrid::setEditor`.
- [ ] **Step 3: Implement** as specified, plus the rule in all three places.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_property_editors.cpp,*test_property_grid.cpp,*test_color_picker.cpp,*test_file_dialog.cpp,*test_theme_file_examples.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_property_editors.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): enum, flags, colour, vector and path editors; custom property editors; drops onto fields`

---

### Task 4: Nested objects and arrays: add, remove, reorder, paging

**Files:**
- Create: `src/core/property_arrays.cpp`, `tests/core/test_property_arrays.cpp`
- Modify: `include/widgetbox/property_grid.hpp`, `src/core/property_grid.cpp`

**Interfaces:**
- Consumes: Tasks 1-3 (`PropertyArray`, `PropertyDesc::children`, rows, the row menu, the drop hooks), 2b-2's drag session (`Widget::setDragSource` or `startDrag`, `DragData::setValue`, `DragOptions`).
- Produces (property_grid.hpp): `inline constexpr std::string_view kPropertyElementFormat = "widgetbox/property-element";` `static constexpr std::size_t PropertyGrid::kArrayPage = 100;` `bool PropertyGrid::insertElement(std::span<const std::string> arrayPath, std::size_t index)`, `bool removeElement(std::span<const std::string> arrayPath, std::size_t index)`, `bool moveElement(std::span<const std::string> arrayPath, std::size_t from, std::size_t to)` (false when the operation is not offered, an index is out of range or the sizes differ; each one structural edit on every object); per Decisions "Arrays and nested objects".

- [ ] **Step 1: Write the failing tests** (`test_property_arrays.cpp`; `Thing { std::vector<std::string> tags; struct Light { double intensity; ColorF color; } light; std::vector<Light> lights; }` with hand-written descriptors):
  - "an object row expands to its children and reads them only then" (counted: `children()` not called before the first expand).
  - "an array shows its size and elements and + appends to every object" (two objects with 2 tags each: "2 elements"; `+`: `insert(o, 2)` for both, one Insert edit `"Add Tags Element"`, "3 elements").
  - "the element menu inserts, removes and moves" (Remove Element on element 0: `remove(o, 0)` per object; Move Down on element 0: `move(o, 0, 1)`).
  - "dragging an element's grip reorders it" (grip of element 2 dropped above element 0: `move(o, 2, 0)`, one Move edit).
  - "arrays of different sizes show their size as mixed and hide the elements" ("— elements", the note "Arrays differ in size", `+` still appends to each).
  - "element expansion follows elements through insert, remove and move" (lights 0 and 1 with light 1 expanded; insert at 0: light 2 (the old 1) expanded; move 2 → 0: element 0 expanded).
  - "an array of 100000 elements shows its first page and reads no more" (counted: `element()` called at most 100 times; "Show 100 more" adds rows 100-199).
  - "an object that contains itself stops at the depth limit" (a recursive `children()`: expanding 40 levels deep builds 32 levels; the deepest row shows "…" and is not expandable).
  - "a setter that resizes an array rebuilds its rows" (a scalar setter that also appends a tag: after the commit the array row reads one more element).
  - "a fixed-size array offers no add, remove or move" (no `+`, menu items absent, no grip).
  - "removing the grid from a structural edit's endEdit is safe" (ASan).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `kPropertyElementFormat`.
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_property_arrays.cpp,*test_property_grid.cpp,*test_property_editors.cpp,*test_drag_drop.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_property_arrays.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): nested objects and arrays in the property grid with add, remove, reorder and paging`

---

### Task 5: Undo: one gesture, one entry; the UndoStack residuals

**Files:**
- Create: `tests/core/test_property_undo.cpp`
- Modify: `include/widgetbox/property_grid.hpp`, `src/core/property_grid.cpp`, `src/core/property_arrays.cpp`, `include/widgetbox/undo.hpp`, `src/core/undo.cpp`
- Test: `tests/core/test_undo.cpp`

**Interfaces:**
- Consumes: Tasks 2-4 (edits, structural edits, `refresh`, `rebuild`), `UndoStack` (`push(std::unique_ptr<UndoCommand>)`, `changed`, `undo`, `redo`), `UndoCommand`, `bindUndoCommands`, `UndoBinding::State`.
- Produces (property_grid.hpp): `PropertyGrid& setUndoStack(UndoStack* stack);` `UndoStack* undoStack() const;` per Decisions "Undo".
- Produces (undo.hpp): `Signal<> UndoStack::destroyed;` (public, emitted first in the destructor, before the bindings' private signal).
- Produces (behaviour, undo.cpp): a bound command removed from its registry gets its bind-time label back; `~State` releases Undo and Redo each in its own try (notes, 2a-1 residuals).

- [ ] **Step 1: Write the failing tests:**
  - test_property_undo.cpp:
    - "a scrub is one undo entry and Escape makes none" (`count()` 1 after a scrub with 10 Moves; `undoLabel() == "Edit Speed"`; `undo()` restores every object; a cancelled scrub leaves `count()` 1).
    - "undo and redo refresh the grid" (the NumberField shows the restored value after `undo()` and `update(0)`).
    - "undo after the grid switched objects writes the original objects" (edit Thing A, `setProperties` for Thing B, `undo()`: A restored, B untouched).
    - "an undo while an edit is open ends the edit without an entry" (mid-scrub, `stack.undo()` of an earlier entry: `editEnded(_, false)`, no new entry, the earlier value restored and shown).
    - "structural edits with save and restore undo and redo" (add an element, `undo()`: the size is back; `redo()`: added again).
    - "structural edits without save and restore push nothing".
    - "undo after the grid is destroyed still writes the values" (ASan; no grid access).
    - "a destroyed stack is dropped by the grid" (ASan; destroy the stack, then scrub: no crash, `undoStack() == nullptr`).
  - test_undo.cpp: "a bound command removed from its registry gets its base label back" (bind Undo, push "Move", remove the command from the registry: its label `"Undo"`; rebinding a new command does not stack prefixes); "a throwing changed handler on Undo still releases Redo" (both disabled with their base labels after the binding dies).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `PropertyGrid::setUndoStack`.
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_property_undo.cpp,*test_undo.cpp,*test_command.cpp,*test_property_arrays.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_property_undo.cpp,*test_undo.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): property grid edits as undo entries; UndoStack::destroyed; fix the UndoBinding residuals`

---

### Task 6: PropertyClass<T>: registering C++ types by hand

**Files:**
- Create: `include/widgetbox/property_class.hpp`, `tests/core/test_property_class.cpp`
- Modify: `include/widgetbox/widgetbox.hpp`

**Interfaces:**
- Consumes: Task 1 (the model), Task 4 (arrays and objects as the grid shows them), Task 5 (undo through `save`/`restore`).
- Produces (property_class.hpp): `template <class T> class PropertyClass` with `template <class M> PropertyClass& field(std::string id, M T::*member, PropertyMeta meta = {}, std::string label = {});` `PropertyClass& property(std::string id, PropertyType type, std::function<PropertyValue(const T&)> get, std::function<void(T&, const PropertyValue&)> set, PropertyMeta meta = {}, std::string label = {});` `template <class S> PropertyClass& object(std::string id, S T::*member, PropertyClass<S> cls, PropertyMeta meta = {}, std::string label = {});` `template <class E> PropertyClass& array(std::string id, std::vector<E> T::*member, PropertyMeta meta = {}, std::string label = {});` `template <class E> PropertyClass& array(std::string id, std::vector<E> T::*member, PropertyClass<E> cls, PropertyMeta meta = {}, std::string label = {});` `PropertyClass& editor(std::string key);` `PropertySet bind(std::vector<T*> objects) const;` per Decisions "PropertyClass<T>" (a member type it cannot map is a compile error naming `property()` as the way out).

- [ ] **Step 1: Write the failing tests** (`test_property_class.cpp`; `enum class Layer { Default, Enemy, Player };` `struct Light { float intensity = 1; ColorF color; bool castShadows = true; };` `struct Obj { std::string name; bool active = true; int count = 0; float speed = 0; Layer layer = Layer::Default; Vec2 offset; Color tint; Light light; std::vector<std::string> tags; std::vector<Light> lights; };`):
  - "fields map to their property types" (name String, active Bool, count Int, speed Float, layer Enum with items, offset Vector of 2, tint Color, light Object, tags and lights Array).
  - "labels default to the nicified id" (`castShadows` → "Cast Shadows").
  - "getters and setters read and write the members of every bound object" (two Objs: `set(1, 3.5)` on speed changes only `objs[1]`; the Color field converts `ColorF` to `Color` rounding).
  - "nested objects and arrays of objects bind through their PropertyClass" (lights element 1's intensity setter writes `objs[0].lights[1].intensity`).
  - "array insert, remove, move, save and restore work on the vectors" (insert a value-initialised element; restore puts the saved vector back).
  - "property() covers a host type and editor() sets the key" (a `Vec3` of the test's as a Vector of 3; `editor("curve")` on the last added).
  - "a grid shows a PropertyClass set and undoes an array edit through it" (end-to-end with a PropertyGrid and an UndoStack).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0); compile error: no `widgetbox/property_class.hpp`.
- [ ] **Step 3: Implement** as specified.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_property_class.cpp,*test_property_undo.cpp,*test_umbrella.cpp"`, the whole suite, `build-text-asan/tests/widgetbox_core_tests -sf="*test_property_class.cpp"`.
- [ ] **Step 5: Commit.** `feat(core): PropertyClass, an optional helper that registers C++ types by hand`

---

### Task 7: The editor shell's inspector; docs, dispositions, CI

**Files:**
- Create: `docs/guides/inspector.md`
- Modify: `examples/editor_shell/main.cpp`, `examples/CMakeLists.txt` (the example comment), `README.md`, `docs/guides/theming.md`, `docs/guides/editing-widgets.md` (a link to the inspector guide), `docs/superpowers/notes/2026-10-21-layer1a-followups.md`

**Interfaces:**
- Consumes: everything above and 2d-1; no new library API (a missing one is a gap in an earlier task: fix it there).
- The example: each Hierarchy item is a `SceneObject` (name, active, layer (Enum Default/Enemy/Player/UI/Water), position and scale (a host `Vec3` through `property()`), rotation (Float, a DragLabel), tint (Color), flags (Static, Navigation, Occluder), tags (an array of strings), light (an object: intensity 0-10, an HDR colour, cast shadows), lights (an array of those), mesh (Path, filter "Meshes" `*.mesh`), and a "curve" custom property drawn by a small host editor registered with `setEditor`). The Hierarchy TreeView is in Multi selection; the Inspector's PropertyGrid (replacing 2d-1's hand-made form) is bound with `PropertyClass<SceneObject>::bind` to the selected objects, uses the shell's UndoStack and `app.fileSystem()`, and the Project panel becomes a `ListView` of asset names that drags `"editor/asset"` text, which the Mesh field accepts.
- The smoke run (a `MemoryFileSystem` again) adds queued real input: select Player, drag the Rotation label right by 40 units (one undo entry, label "Edit Rotation"), Primary+Z (restored, shown), type a name into Name and Enter, Primary-click Main Camera too (Position X shows the dash where they differ), type 5 into Position X and Enter (both X are 5, Y kept per object), click Tags' `+` (3 elements), drag element 2's grip above element 0 (reordered), open Tint's ColorButton and press in the area's top-right, then Escape (restored), click Mesh's "…", double-click a `.mesh` file (the path is set), drag an asset from the Project list onto Mesh (the path is the asset's), type "light" into the search field (only the Light rows and their category show), clear it, collapse a category (it stays collapsed after selecting another object).

- [ ] **Step 1: Extend the example and its smoke checks.** `cmake --build build-clang` (exit 0); `ctest --test-dir build-clang -R example_editor_shell` fails until they pass.
- [ ] **Step 2: Implement** them.
- [ ] **Step 3: Update the docs and the notes.** README: the Layer 2d-2 inspector (a short `PropertyClass` example and a hand-written descriptor), release notes (`Role` gained `PropertyGrid`, `PropertyRow`, `PropertyCategory`; `UndoStack::destroyed`; the UndoBinding label fix). `docs/guides/inspector.md`: descriptors and `PropertySet`, object indices and multi-object editing, mixed values, edits and transactions (with and without an `UndoStack`), custom editors and replacing built-in ones, drops onto fields, arrays and objects (`PropertyArray`, `save`/`restore`), errors from host code, `PropertyClass`, and what 2e's `TextEdit` will plug into. theming.md section 2's parts table: PropertyGrid, PropertyCategory (`arrow`), PropertyRow (`arrow`, `grip`, `insert`, tag `drop`), `Label.property-error`, `Label.property-note`. Notes: mark done in place the two 2a-1 UndoStack residuals (Task 5) and the design-scope inspector row; add a "From Layer 2d-2" section for anything new. Duplicate no row.
- [ ] **Step 4: Verify.** `grep -nE '(->|\.)(measure|arrange)\(' src/core/property*.cpp`: only the cached forms. Then, each after its `cmake --build` exits 0: `ctest --test-dir build --output-on-failure`, `ctest --test-dir build-clang`, `ctest --test-dir build-text-asan`, `ctest --test-dir build-asan-sdl3`, `cmake -DJOB=default -P tools/ci/run.cmake`, `cmake -DJOB=tsan -P tools/ci/run.cmake`, `cmake -DJOB=android -P tools/ci/run.cmake` (the mobile smoke still passes; the only device step).
- [ ] **Step 5: Commit.** `feat(examples): a property-grid inspector in the editor shell; docs and dispositions for Layer 2d`

---

## Disposition (2d-2 scope and notes items)

| Item | Where |
|---|---|
| Property grid; adapter-based descriptors (name, type, getter and setter, metadata) (design §2 goal 3, §6 "2d") | 2d-2 Tasks 1, 2 |
| A fitting editor for each built-in type (design §2 goal 3) | 2d-2 Tasks 2, 3 |
| Custom editors for host types and replacing any built-in one (design §2 goal 3) | 2d-2 Task 3 (`setEditor`) |
| An optional helper that registers C++ types by hand; no reflection system (design §2 goal 3, §3) | 2d-2 Task 6 (`PropertyClass<T>`) |
| Multi-object editing with a mixed-value display (design §6 "Inspector contract") | 2d-2 Tasks 2, 3 |
| Arrays, lists and nested objects with add, remove and reorder (design §6 "Inspector contract") | 2d-2 Task 4 |
| Edit transactions: one gesture, one undo entry in the host's undo system (design §6 "Inspector contract", "Undo") | 2d-2 Tasks 2, 5 |
| Dragging an asset onto an inspector field (design §2 goal 6) | 2d-2 Task 3 |
| UndoStack residuals: a removed command's label; `~State` releasing both in one try (notes, 2a-1 final review → 2d) | 2d-2 Task 5 |
| A multi-line string editor (2e's `TextEdit`) | Hook: the editor registry (`setEditor("string", ...)`); the editor itself is 2e's |
| Virtualized property rows; prefab overrides; whole-object copy and paste | Out of scope (Decisions) |

---

## Revision log

Preflight rulings (`.superpowers/sdd/2026-10-25-layer2d2-property-grid/preflight.md`) and final-review fixes are recorded here as they are applied, in the 2b and 2c plans' form ("P1: what changed (where)").

- 2d-1 preflight (`.superpowers/sdd/2026-10-25-layer2d-editing-widgets/preflight.md`, rulings P7, P10-P15, P20-P22, applied to 2d-1): the editor guarantees 2d-1 now gives are recorded where this plan consumes them: mixed NumberField commits, DragLabel Escape, throwing setters mid-scrub, `setValue` and `ComboBox::setText` during refresh, ColorButton sessions and Escape, and `formatDecimal`'s decimals for large values (Decisions "Edits", "The model" text forms, Tasks 2 and 3 Consumes).

Preflight rulings P1-P21 (`.superpowers/sdd/2026-10-25-layer2d2-property-grid/preflight.md`, accepted as written on 2026-10-26; the plan was written before 2d-1 was merged):

- P1: the grid holds its PropertySet, descs and editor factories by shared_ptr; host callbacks run from a stack copy, liveness checked after (Task 2).
- P2: "being edited" also covers an open widget session or a focused TextField/ComboBox with typed text; blur commits are deferred to afterLayout (Task 2).
- P3: a setter error or history change detaches the row's context until the editor's session ends (Tasks 2, 5).
- P4: begin() marks the edit open before beginEdit; commit()/cancel() mark it closed before endEdit; an edit with no set pushes no undo entry (Task 2).
- P5: "history moved" is read from UndoStack index()/count(), pushes ignored; refresh from a command never throws (Task 5).
- P6: every commit, cancel, structural edit and undo/redo refreshes shown rows and re-reads shown array sizes; children()/size/element errors show "Error: ..." (Tasks 2, 4).
- P7: PropertyArray::move rotates the element to `to` (std::rotate); a drop at insertion index i maps to i > from ? i - 1 : i (Tasks 4, 6).
- P8: the Custom alternative is `PropertyCustom { std::any value; }` (Task 1).
- P9: tests build paths through a local helper; the span signatures stay (Tasks 2, 4).
- P10: UndoBinding release restores label then enabled, each in its own try (Task 5).
- P11: built-in editors re-apply meta on refresh; Vector/Enum/Flags whose shape changed are rebuilt (Tasks 2, 3).
- P12: the path editor starts in parentPath(value, fs->pathStyle()) only for absolute values; OpenMultiple acts as Open; done is liveness-guarded (Task 3).
- P13: drops answer Link, else Copy, else Move; PropertyRow overrides dragOver/dragLeave/drop for field and element drops (Tasks 3, 4).
- P14: Task 3 lists the three theme files; Task 4 lists CMakeLists.txt.
- P15: the two removal tests also assert the parent is empty and no further hook ran (Tasks 3, 4).
- P16: new tests: a setter removing its property; NaN in one object; a thousand objects; undo while typing (Tasks 2, 5).
- P17: Task 7 marks the 2a-1 UndoStack residuals done, adds "From Layer 2d-2" to the notes, replaces the Transform-form smoke checks with grid checks (file-dialog checks stay), and uses PropertyClass::property for Path and Flags fields.
- P18: the refresh timer re-arms itself from its callback (Context::addTimer is one-shot) (Task 2).
- P19: PropertyClass<E> overloads take const PropertyClass<E>&; type mapping checks bool first (Task 6).
- P20: HDR colour text uses untrimmed 4-decimal numbers (Task 1).
- P21: depths are 0-based; depth 31 (a 32-segment path) is the deepest built row, not expandable, showing "..."; a 33-segment path has no row (Task 4).

Final review (2026-10-26), one fix wave (ce16935) plus a controller hardening:

- I1: owed blur text is committed before collapse, category toggles, setFilterText, setCategoriesShown and "Show 100 more" drop rows (rows dropped by an array resize or an undo are for elements that no longer exist; their text is dropped).
- I2: begin() clears the detached flag a throwing setter left, so a custom editor's next gesture applies.
- I3: typed text in a mixed NumberField or vector survives refreshes; Enter writes every object.
- I4: a cancel whose restoring setter drops the row keeps restoring and ends the edit once.
- I5: README and inspector.md capture the selection by value; the rule is stated.
- M1-M4, Q1-Q6: structural entries pushed when the grid is removed; cached array rows; initializer_list overloads; doc order and wording; expansion remap only for the original set; smoke expands Tags with Key::Right.
- N1: setRowExpanded/setCategoryExpanded copy their path/name before the flush runs host code.
