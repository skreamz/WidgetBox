# The inspector: property grids

WidgetBox has an inspector that grows with the host's engine:

- the property model (`<widgetbox/property.hpp>`): descriptors with getters and setters, values, metadata and their text forms;
- `PropertyGrid` (`<widgetbox/property_grid.hpp>`): rows of real editors under collapsible categories, multi-object editing with mixed values, nested objects and arrays, custom editors, drops onto fields, search, and one edit transaction (and one undo entry) per gesture;
- `PropertyClass<T>` (`<widgetbox/property_class.hpp>`): an optional, header-only helper that describes a C++ type member by member.

WidgetBox owns no reflection system. The host describes its types, by hand or through `PropertyClass`. Everything here is in `widgetbox::core`. The editors are the [editing widgets](editing-widgets.md), and their theme parts, with the grid's own, are in the [theming guide](theming.md), section 2.

The `widgetbox_editor_shell` example inspects the objects selected in its Hierarchy with a grid bound through `PropertyClass<SceneObject>`.

## 1. Descriptors and the PropertySet

A grid shows a `PropertySet`:

```cpp
struct PropertySet {
    std::size_t objects;                    // the selection size
    std::vector<PropertyDesc> properties;
    std::function<void(const PropertyEdit&)> beginEdit;            // optional
    std::function<void(const PropertyEdit&, bool committed)> endEdit;  // optional
};
```

Each `PropertyDesc` describes one property of every selected object:

- `id`: unique among its siblings. It is the property's segment in a path (`{"light", "intensity"}`).
- `label`: empty gives `nicifyPropertyName(id)`. camelCase and snake_case split into capitalised words and a leading `m_` is dropped, so `castShadows` and `m_cast_shadows` both read "Cast Shadows".
- `type`: `Bool`, `Int`, `Float`, `String`, `Enum`, `Flags`, `Color`, `Vector`, `Path`, `Object`, `Array` or `Custom`.
- `editor`: an editor key. Empty means the type's built-in editor (section 5).
- `editorFactory`: this property's own editor, used in place of the key's and the type's (section 5).
- `meta`: `PropertyMeta`. Every field is optional:
  - `category`, `tooltip` and `readOnly`;
  - for numbers: `minimum`, `maximum`, `step`, `dragSpeed` and `decimals`;
  - for Enum and Flags: `enumItems`;
  - for String: `suggestions` (they make the editor a ComboBox);
  - for Path: `fileFilters` and `pathMode`;
  - for Color: `alpha` and `hdr`;
  - for Vector: `componentLabels`;
  - `defaultValue`, which enables "Reset to Default";
  - `equals`, which compares Custom values;
  - `acceptDrop` (section 6);
  - `validate`, which refuses a value with a message (section 5, "Refusing an edit").
- `get(object)` and `set(object, value)`: plain functions over the object's index in the selection. Without a setter the property is read-only.
- `children` (Object) and `array` (Array): section 7.

Values travel as a `PropertyValue`, a `std::variant`. Each type uses exactly one alternative:

| Type | Alternative |
|---|---|
| Bool | `bool` |
| Int, Enum, Flags | `std::int64_t` |
| Float | `double` |
| String, Path | `std::string` |
| Color | `ColorF` |
| Vector | `PropertyVector` (2 to 4 components) |
| Custom | `PropertyCustom{std::any}` |
| Object, Array | none (`std::monostate`) |

A getter that answers another alternative shows as an error in its row. A setter is only ever passed its type's alternative.

A hand-written descriptor:

```cpp
wb::PropertyDesc speed;
speed.id = "speed";
speed.type = wb::PropertyType::Float;
speed.meta = {.category = "Movement", .tooltip = "Units per second", .minimum = 0, .maximum = 50};
// A copy of the selection: undo entries call get and set after the selection changed (§3).
speed.get = [sel = selection](std::size_t o) { return wb::PropertyValue(double(sel[o]->speed)); };
speed.set = [sel = selection](std::size_t o, const wb::PropertyValue& v) { sel[o]->speed = float(std::get<double>(v)); };

auto& grid = inspector.add<wb::PropertyGrid>();
grid.setProperties({.objects = selection.size(), .properties = {speed}});
```

Categories are listed in the order they first appear. Properties without a category come first, above every header. `setCategoriesShown(false)` lists every property flat, in declaration order. A click, Enter or Space on a header collapses it. Collapsed categories (by name) and expanded rows (by path) are remembered across `setProperties`.

`setProperties` reconciles. A row whose path, type and editor key are unchanged keeps its widgets, and its editor is refreshed. So focus, the scroll offset, typed text and an open popup survive a selection change between objects of the same type. `refresh()` reads every shown row's values again. `rebuild()` also reads children and array sizes again. `setRefreshInterval(seconds)` refreshes on a repeating timer, for values that change on their own. A refresh never replaces text being typed, in a mixed field too, and text owed by a field's blur commits before anything rebuilds the rows (a collapse, a category toggle, the filter, `setCategoriesShown`, "Show 100 more").

Children and arrays are read only while their row is expanded, or while a search needs them.

**Search.** The search field (`setSearchVisible`; `setFilterText` sets it; on a phone it asks for a search keyboard, `TextInputKind::Search`) shows the rows whose labels contain the text, ASCII case-insensitively, with their ancestors and categories. The stored expansion is not changed and returns when the filter clears. A search explores at most 4096 properties per change of the filter, and only an array's first page. Past that limit, top-level properties still match by their label, but nothing below them is explored.

## 2. Objects, indices and multi-object editing

The grid never sees the host's objects, only indices from 0 to `objects - 1`. The host maps them to its selection. One descriptor list serves every object.

A row is mixed when any object's value differs from object 0's, compared with `propertyValuesEqual`:

- doubles (and colour channels and vector components) are equal when both are NaN;
- Custom values are equal only when `meta.equals` says so (without it, several objects always show as mixed);
- a Vector is mixed per component, and Flags per bit.

`PropertyEditorContext::mixed()` stays false when all the objects agree.

How each editor shows a mixed value:

| Editor | Mixed display |
|---|---|
| NumberField | the em dash |
| Checkbox | indeterminate |
| ColorButton | its hatch |
| Dropdown | nothing selected, with the "—" placeholder |
| TextField, ComboBox | empty text with the "—" placeholder |
| Flags | the em dash on its button; in its popup, an indeterminate box for each bit that differs |
| Array | "— elements" for the count |

A NumberField holds finite values only, so a non-finite Int or Float value (NaN, infinity) also shows the dash, even when every object agrees.

An edit writes every object. A component of a vector, or one bit of a flags value, is written per object: editing Position X sets X on each object and leaves each Y and Z as it was. With 0 objects the rows are read-only with empty values. Rows are read-only too for a property without a setter, `meta.readOnly`, or the grid's `setReadOnly(true)`.

The grid is not virtualized. Rows are built lazily for what is expanded, and arrays are paged. A thousand selected objects work, since each read is one getter call per object.

## 3. Edits and transactions

Every editor drives its row's `PropertyEditorContext`:

- `begin()`: snapshots every object's value, then calls `beginEdit`, then emits `editBegun`;
- `preview(v)`: sets v on every object;
- `previewEach(fn)`: sets `fn(snapshot, object)` on each object;
- `commit()`: calls `endEdit(edit, true)`, pushes the undo entry, then emits `editEnded(edit, true)`;
- `cancel()`: restores the snapshots, then calls `endEdit(edit, false)` and emits `editEnded(edit, false)`;
- `apply(v)`: begin, preview and commit in one.

At most one edit is open per grid. Beginning on another row commits the open one first. After every commit or cancel the shown rows are read back, since setters may clamp, and array sizes are read again.

One gesture is one edit:

| Editor | One edit is |
|---|---|
| NumberField | a scrub (by the field or by the row's `DragLabel`), or a typed entry |
| ColorButton | its whole popup session; Escape restores every object |
| TextField | a commit on Enter, Tab-away or blur; Escape reverts the typed text |
| Checkbox, Dropdown, ComboBox | each choice |
| Flags | each box toggled |
| Array | each insert, remove or move |

`PropertyEdit` names the edit: its `kind` (`Value`, `Insert`, `Remove` or `Move`), its `path` and its `label`. The labels are "Edit Rotation", "Paste Rotation", "Reset Rotation", "Drop on Mesh", "Add Tags Element", "Remove Tags Element" and "Move Tags Element".

**Without an UndoStack**, the host makes its own history from `beginEdit` and `endEdit` (or `editBegun` and `editEnded`). It reads the values before the edit in `beginEdit` and after it in `endEdit(edit, true)`.

**With an UndoStack** (`grid.setUndoStack(&stack)`), each committed edit in which a value was set pushes one entry labelled with the edit's label:

- A value edit holds every object's value before and after, and the property's setter.
- A structural edit holds every object's `PropertyArray::save` snapshots before and after, and `restore`. An array without `save` and `restore` pushes nothing; the host's `endEdit` may push its own entry.
- A cancelled edit, and one in which nothing was set, push nothing.

Undoing or redoing an entry writes every object the edit was made on, whichever objects the grid shows now. So a descriptor's `get` and `set` must bind the objects they were made for: copy the selection into them, as `PropertyClass::bind` does, rather than capture a live selection by reference. An entry calls them after the selection changed. A structural entry also moves the elements' stored expansion back (or forward again), while the grid still shows the set the entry was made on. Then it refreshes the grid if the grid still exists and shows that property (it rebuilds the array's rows for a structural entry). Entries keep working after the grid is gone, so the objects must outlive the stack's entries.

A setter or `restore` that throws during an undo or redo does not stop the others. Every object is written and the grid refreshed, then the first error propagates out of `UndoStack::undo()` or `redo()`, whose index is unchanged.

When the history moves while an edit is open (an undo, redo or clear: `UndoStack::historyRevision()` changes), the history wins. Pushes, merges and limit drops do not count as moves. The grid ends the edit without restoring and without an entry: it calls `endEdit(edit, false)` (whose errors are swallowed), then emits `editEnded(edit, false)`. The rest of that gesture is ignored, and the rows refresh.

`UndoStack::destroyed` is emitted first in the stack's destructor. Through it the grid drops a stack that dies before it.

## 4. Errors from host code

Getters, setters, `children()`, `PropertyArray` calls, the edit hooks, editor factories and `acceptDrop` are host code. They may throw, call `setProperties` or `rebuild`, or remove the grid. The grid stays consistent, an open edit ends exactly once, and nothing runs after the grid was removed.

- **A getter that throws**, or answers the wrong alternative, shows "Error: <what>" in the value column (a Label tagged `property-error`) until a later read succeeds. A throw from `children()`, `size` or `element` shows the same way in its Object or Array row.
- **A setter that throws** ends the edit with `cancel()`: every object is restored (restore errors are swallowed) and the row refreshes. Then the exception propagates from the event handler. The rest of the editor's session is ignored.
- **A throwing `endEdit`** still ends the edit. The undo entry, `editEnded` and the refresh run, in that order, then the exception propagates.
- **A throwing `save()`** ends a structural edit uncommitted.
- **A throwing structural operation** restores every object (when the array has `save` and `restore`), ends the edit with `endEdit(edit, false)`, rebuilds, then propagates.
- **`setProperties` or `rebuild` from a hook** while an edit is open first commits it.
- **A restoring setter that calls `setProperties`** during a cancel does not cut it short: every object is restored, and `endEdit(edit, false)` and `editEnded` run once. Only the grid's removal stops the hooks.
- **A grid removed or destroyed with an edit open** (by its window closing, or from host code) calls `endEdit(edit, true)` once and still pushes the undo entry for the values written. Public calls on the grid do nothing inside that hook. A removal asked from one of that edit's own hooks (`beginEdit`, a setter, `endEdit`) calls no `endEdit`: no further hook runs, and only the undo entry is pushed.
- **A structural operation that removes the grid** ends the edit with no further hook. With `save` and `restore` it is still one undo entry, whose first undo saves the objects' state after the edit.

## 5. Editors: built-in, custom and replaced

The built-in editor keys:

| Key | Editor |
|---|---|
| `"bool"` | a Checkbox |
| `"int"`, `"float"` | a NumberField scrubbed by the row's `DragLabel` (range, step, drag speed, decimals) |
| `"string"` | a TextField, or a ComboBox of `meta.suggestions` |
| `"enum"` | a Dropdown of the items (a value no item has shows "(<value>)") |
| `"flags"` | a Button naming the set items, which opens a popup with a Checkbox per item |
| `"color"` | a ColorButton (`meta.alpha`, `meta.hdr`) |
| `"vector"` | a NumberField per component, prefixed by `meta.componentLabels` |
| `"path"` | a TextField and a "…" Button opening `openFileDialog` on `grid.fileSystem()` |
| `"text"` | a multi-line TextEdit for String rows, chosen per property (`PropertyDesc::editor = "text"`, or `PropertyClass`'s `editor("text")`) |

The path editor's dialog uses `meta.pathMode` and `meta.fileFilters`. It starts in the value's folder when the value is an absolute path, and its button is hidden without a file system: give the grid one with `grid.setFileSystem(app.fileSystem())`.

Object, Array and Custom rows have no built-in editor. When their `editor` key is set, that editor shows in the value column. A Custom row needs a key: without a registered factory it shows "No editor for '<key>'".

A custom editor is a `PropertyEditorFactory` registered under a key with `setEditor(key, factory)`:

- `create(parent, ctx)` adds the editor under `parent` and returns it;
- `refresh(editor, ctx)` updates it after the values changed outside its own edit.

The editor talks to the grid only through `ctx`: `value(o)`, `mixed()`, `readOnly()`, and the edit calls from section 3. The context lives as long as its row, so an editor may keep a reference to it.

```cpp
wb::PropertyEditorFactory curve;
curve.create = [](wb::Widget& parent, wb::PropertyEditorContext& ctx) -> wb::Widget& {
    auto& view = parent.add<CurveView>();
    view.show(curveOf(ctx.value()), ctx.mixed());
    view.onEdited([&ctx](const Curve& c) { ctx.apply(wb::PropertyCustom{std::any(c)}); });
    return view;
};
curve.refresh = [](wb::Widget& w, wb::PropertyEditorContext& ctx) {
    static_cast<CurveView&>(w).show(curveOf(ctx.value()), ctx.mixed());
};
grid.setEditor("curve", curve);  // rows whose PropertyDesc::editor is "curve"
```

The `widgetbox_editor_shell` example registers three: "curve" (much like the one above), "switch" (a `Switch` for its Bool Active) and "date" (a `DateField` for an optional date held in a Custom value). Its Name property has a validator: an empty name, or another object's, is refused.

Registering a built-in key (`setEditor("float", ...)`) replaces that built-in editor. An empty `create` removes a custom key, or restores the built-in one. Changes apply the next time the rows are laid out again: `rebuild()`, `setProperties`, an expansion, the filter or `setCategoriesShown`.

A `create` that throws leaves the row showing "Error: <what>", and the exception propagates once the rows are built. That factory is not run again for the row until the key's factory changes, so a host recovers by registering a working one and rebuilding.

**One property's own editor**. `PropertyDesc::editorFactory` gives one property an editor without registering a key. When it is set (with a `create`), it wins over both the `editor` key and the type's editor. It works the same way for array elements, children and Object, Array and Custom rows:

```cpp
static const auto picker = std::make_shared<const wb::PropertyEditorFactory>(wb::PropertyEditorFactory{
    .create = [](wb::Widget& parent, wb::PropertyEditorContext& ctx) -> wb::Widget& { /* ... */ },
});
desc.editorFactory = picker;  // shared by every descriptor that uses it
```

A row keeps its editor across `setProperties` while the factory is the same object. Another factory, or none, builds the editor again. So share one factory between descriptors rather than making a new one for each `setProperties`.

**Refusing an edit**. `meta.validate` sees each value before it is set. An answer that is not empty refuses the value and says why:

```cpp
desc.meta.validate = [](const wb::PropertyValue& v) -> std::optional<std::string> {
    if (std::get<std::string>(v).empty()) return "A name is required";
    return std::nullopt;
};
```

- It runs on every path that sets a value: Enter, blur, a scrub or stepper, a pick, a toggle, a drop, Paste and Reset to Default. It runs once per value, not once per object. A refused value is set on no object.
- `ctx.apply(v)` asks before the edit begins, so a refused apply runs no edit hook. During a scrub, each value is asked about. Refused ones are skipped, and the release commits the last accepted value, or ends the edit uncommitted when none was accepted.
- The edit stays open: the editor keeps what the user entered, and its focus. While the refusal shows, the editor is marked `:invalid` and the message shows under the row (a Label tagged `property-error`):
  - Text fields take the message through `Widget::setInvalidReason`, which sets `WidgetState::Invalid` and makes the message their accessible description (an accessible description the app set still wins). This covers the "string", "int", "float" and "path" editors, each "vector" field, and any TextField inside a custom editor.
  - Other editors (Checkbox, Dropdown, ColorButton, the flags Button, the "text" editor, a custom widget) take it through their own `setInvalidReason`.
  - The built-in themes draw each built-in editor with a danger border (a Checkbox on its indicator). A custom editor's own type shows the state only with a `:invalid` rule in your theme, for example `CurveView:invalid { border-color: $danger }`.
- The refusal ends when a value is accepted, when the edit is cancelled (`ctx.cancel()`, or Escape during a scrub), when Escape reaches the row (the property's value shows again; the built-in editors pass Escape to the row while it shows, even over text typed since), or when an undo or redo writes the property. `setProperties` and `rebuild()` end it too. Until then the grid does not refresh the editor, so what was refused stays visible. `ctx.refusal()` gives the message.
- A validator that throws is treated like a setter that throws: the edit is cancelled, every object is restored, and the exception propagates.

Built-in editors re-apply the meta whenever they refresh. An Enum or Flags editor whose items changed, a Vector editor whose component count changed, and a String editor whose suggestions appeared or went are built again by the same built-in factory, and keep focus.

**The multi-line `"text"` editor**. A String row whose editor key is `"text"` shows a `TextEdit` instead of a TextField:

```cpp
obj.field("description", &SceneObject::description).editor("text");  // PropertyClass
desc.editor = "text";                                                  // or a hand-made PropertyDesc
```

- It wraps at the value column's width (`WrapMode::Viewport`) and is as tall as its text, from 1 to 8 rows, then scrolls. Enter inserts a line break; Tab and Shift+Tab leave it (`setTabMovesFocus(true)`).
- It commits the text (`ctx.apply`, one edit labelled "Edit <label>", one `UndoStack` entry) on Primary+Enter, and when focus leaves the editor, if the text differs from the value it showed. Its own find bar and the popups anchored at it (its context menu, popups opened through `openPopupAt`) do not count as leaving: while one of them holds focus the gesture goes on, and the commit runs when focus goes anywhere but back to the editor.
- A commit keeps the caret, the selections and the editor's own history. While the editor is focused, Primary+Z undoes inside its text, so a host binding Primary+Z to its `UndoStack` reaches the committed edit only once focus is elsewhere (the editor shell's smoke run clicks the Hierarchy, then presses Primary+Z).
- Escape with changed text restores the value and is consumed; otherwise it bubbles.
- `refresh` leaves a focused editor holding changed text alone, as the `"string"` editor does.
- Mixed values show an empty text with the em dash placeholder. A read-only row makes the editor read-only as well as disabled.
- Its context menu (a context click on the text, or the Menu key) holds the TextEdit's editing items, a separator, then the row menu's items: "Copy Value", "Paste Value", "Reset to Default" and, for array elements, the array items. Each first commits the typed text.

The `"string"` key keeps its single-line TextField, so a host sets `"text"` on the properties that need several lines. Like every built-in key, `"text"` can be replaced with `setEditor`.

## 6. Drops onto fields

A row whose `meta.acceptDrop` answers a value for a drag is a drop target:

```cpp
meta.acceptDrop = [](const wb::DragEvent& e) -> std::optional<wb::PropertyValue> {
    const auto asset = e.data.text("editor/asset");
    if (!asset || !asset->ends_with(".mesh")) return std::nullopt;  // refused
    return wb::PropertyValue(std::string(*asset));
};
```

While such a drag is over the row (or its editor) and the row is writable, the row accepts it. The action is Link when the source allows it, else Copy, else Move. The row is tagged `drop` until the drag leaves; a tag the host gave the row comes back afterwards. The drop applies the value to every object as one edit labelled "Drop on <label>". The source can be any drag: an item view with `setDragEnabled(true)` that adds its own format in `dragStarting`, as the editor shell's Project list does, or files from the OS (`DragData::files()`).

## 7. Nested objects and arrays

**An Object row** reads `children()` when it is expanded. That is one descriptor list for every object; the children's getters take the object index, like any other. Rows are indented by `kIndent` (12) per depth. Depth 31 (a 32-segment path) is the deepest row: it is not expandable and shows "…". An object that contains itself stops there.

**An Array row** has a `PropertyArray`:

```cpp
struct PropertyArray {
    std::function<std::size_t(std::size_t object)> size;
    std::function<PropertyDesc(std::size_t index)> element;  // its getter and setter take the object
    // Optional; empty: not offered.
    std::function<void(std::size_t object, std::size_t index)> insert, remove;
    std::function<void(std::size_t object, std::size_t from, std::size_t to)> move;
    std::function<std::any(std::size_t object)> save;
    std::function<void(std::size_t object, const std::any&)> restore;
};
```

- **The count.** The row shows "N elements", or "— elements" when the objects' sizes differ. With `insert` it also shows a "+" button that appends an element to every object, at each one's own end.
- **The elements.** Expanded, the element rows follow: "Element k" unless the element descriptor has a label, with the array's path plus the decimal index as their path. They show 100 at a time (`kArrayPage`): "Show 100 more" adds a page. When an array shrinks, pages past its end are forgotten.
- **Different sizes.** While the objects' sizes differ no element shows, only a note: "Arrays differ in size".
- **The row menu.** On an element: "Insert Element Above", "Remove Element", "Move Up" and "Move Down". On the array: "Add Element". Each is offered when its operation is.
- **Dragging.** An element of an array with `move` shows a grip. Dragging it over the elements of the same array shows an insertion line, and the drop moves the element there.
- **The calls.** `insertElement`, `removeElement` and `moveElement` do the same from code.

`move(o, from, to)` takes the element out of `from` so that it ends at index `to` (`std::rotate`): `move(o, 2, 0)` turns `[a, b, c]` into `[c, a, b]`. A drop at insertion index i maps to `to = i > from ? i - 1 : i`.

A structural edit runs on every object between `beginEdit` and `endEdit`, and is refused unless every object has the same size (except "+"). `save` and `restore` snapshot each object's whole array, so the edit can be undone (section 3). The expansion of element rows follows their elements: indices shift past an insert or remove, and a moved element carries its own.

A `size` or `element` that threw is retried on `rebuild()`, on a collapse and expand, or when the array's size changes.

## 8. Copy, Paste and the text forms

The row menu (a context click, or the Menu key) offers:

- **Copy**: `propertyValueToText`, to the clipboard;
- **Paste**: `propertyValueFromText` of the clipboard, as one edit labelled "Paste <label>", disabled when the text does not read;
- **Reset to Default**: with `meta.defaultValue`.

Over the text of a built-in editor (a String, Path, suggestion, number or vector row, and the `"text"` editor), the field's own edit menu opens instead, with these items after Undo, Cut, Copy, Paste and Select All. Each first commits the typed text. In an editor of your own, a `TextField`'s edit menu takes the place of the row menu; `setEditMenu(false)` on the field gives the row menu back.

The text forms:

| Type | Text |
|---|---|
| Bool | `true`, `false` |
| Int | a decimal integer, read exactly ("1.5", "1,000" and "1e3" are refused) |
| Float | up to 9 decimals; Paste also takes `nan`, `inf` and `-inf` |
| String, Path | the text itself |
| Enum | the item's name; Paste takes only a defined item's name or value |
| Flags | the item names joined by `\|` (`Static\|Occluder`), or `0` |
| Color | `#RRGGBBAA`, or `(r, g, b, a)` with 4 decimals when HDR |
| Vector | `(x, y, z)` |
| Object, Array, Custom | none: Copy is disabled and Paste refuses |

Paste ignores spaces, tabs and line ends around the text, except for String and Path. A Vector's component count comes from the text, and the grid refuses a count that differs from the row's.

## 9. PropertyClass

`PropertyClass<T>` describes a type member by member and binds objects of it:

```cpp
wb::PropertyClass<Light> light;
light.field("intensity", &Light::intensity, {.minimum = 0, .maximum = 10})
     .field("color", &Light::color, {.hdr = true})
     .field("castShadows", &Light::castShadows);

wb::PropertyClass<SceneObject> obj;
obj.field("name", &SceneObject::name)
   .field("layer", &SceneObject::layer, {.enumItems = layers})       // an enum with items: Enum
   .property("position", wb::PropertyType::Vector,                    // a host type
             [](const SceneObject& o) { return toValue(o.position); },
             [](SceneObject& o, const wb::PropertyValue& v) { o.position = toVec3(v); },
             {.category = "Transform"})
   .property("mesh", wb::PropertyType::Path, getMesh, setMesh, {.fileFilters = {{"Meshes", {"*.mesh"}}}})
   .array("tags", &SceneObject::tags, wb::PropertyMeta{})             // a vector of a field type
   .object("light", &SceneObject::light, light)                       // a nested struct
   .array("lights", &SceneObject::lights, light);                     // a vector of a class
grid.setProperties(obj.bind({&a, &b}));
```

- **`field`** maps member types: `bool` to Bool; integral types to Int; floating point to Float; `std::string` to String; `Color` and `ColorF` to Color; `Vec2` to a Vector of 2; enumerations to Enum when `meta.enumItems` is given, else Int. Members of a public base class are accepted. Integers are written back saturated to the member's range, and an unsigned 64-bit value above the Int range reads as the largest Int. Any other type, a const member, Path and Flags fail to compile: declare them with `property()`.
- **`property`** takes a getter and a setter of the host's own, for a host type such as a `Vec3`, a computed value, Path, Flags or Custom. An empty setter makes the property read-only.
- **`object`** nests a struct described by another `PropertyClass`.
- **`array`** wraps a `std::vector`, of a field type or of a class described by a `PropertyClass<E>`. It supplies insert (a value-initialised `E`), remove, move, save and restore, which copy the vector, so `E` must be copyable. The elements take the array's meta without its category, tooltip and default value. For a vector of a field type that is a class (`std::string`, `Vec2`), pass `PropertyMeta{}`, not a bare `{}`, as the third argument: `{}` is ambiguous with the `PropertyClass<E>` overload, which takes the element's registered class as its third argument.
- **`editor(key)`** sets the editor key of the property added last.
- **`bind(objects)`** returns a `PropertySet` whose functions hold the pointers. The objects must outlive the set, every grid showing it and every undo entry made from it.

`PropertyClass` is a helper, not reflection: nothing is discovered, and a hand-written `PropertySet` can do everything it does.

## 10. Out of scope

- **Virtualized rows.** Rows are lazy and arrays paged; a grid of thousands of expanded rows is the host's to page or filter.
- **Prefab-style overrides and per-property "modified" markers.** Host editors and tags can add them.
- **Undo for structural edits of arrays without `save` and `restore`.**
- **Copy and paste of whole objects or arrays.**
