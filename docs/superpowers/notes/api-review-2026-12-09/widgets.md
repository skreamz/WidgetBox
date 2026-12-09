# API review: widgets slice (25 headers)

**BREAK-NOW: 6 | ADDITIVE-LATER: 11 | DOC: 2** (plus "Other": 4 one-liners)
Most of the slice follows the house conventions closely: fluent `T&` setters, `setTooltip` re-declared per class, `onX` connectors, Passkey construction, and "emits nothing" documented on every setter.
The six BREAK-NOW items are each small, and each one is a type or a name that users bind lambdas to or call by name.

Call-site counts are `grep -rn` over src/ tests/ examples/ (include/ excluded unless stated).

---

## BREAK-NOW

### B1. `TouchButton::setLabel` / `label()` hide `Widget::setLabel` / `label()` with a different meaning
- `touch_controls.hpp:139-140`: `TouchButton& setLabel(std::string label); const std::string& label() const;`
- These two set and read the **visible text**. `Widget::label()` / `setLabel` (`widget.hpp:382-383`) are the **accessible name**, and they are not virtual. So `static_cast<Widget&>(btn).setLabel("Jump")` sets the screen-reader name, and `btn.setLabel("Jump")` changes what is drawn. The class's own doc admits the split: "Screen readers use Widget::label() first". The return types also differ (`const std::string&` here, `string_view` on Widget).
- **Proposed:** rename to `setText(std::string)` / `const std::string& text() const`, and leave `label()` as Widget's. Every other text-bearing widget already uses `text()` for the visible string: Button (`widgets.hpp:89`), Label (`widgets.hpp:52`), ToolButton (`toolbar.hpp` `text()`), MenuItem, MenuBarItem, Toast. The constructor parameter can stay positional.
- **Later-break:** the rename after 1.0 breaks every `setLabel`/`label()` call on a TouchButton. Keeping the name leaves a permanent two-meanings footgun.
- **Cost:** about 2 explicit `setLabel`/`label()` calls (touch_controls.cpp and its tests). Constructor uses (14 `add<TouchButton>(...)`) are unaffected.
- Related, no rename needed: `ButtonPrompt::setLabel` (`button_prompt.hpp:54`) also hides `Widget::setLabel` non-virtually. There the meaning is the same, but a call through `Widget&` skips the prompt's `refresh()` (relayout). See O2.

### B2. `SpanLayerId` / `DecorationLayerId` are plain `uint16_t` aliases, and 0 is a valid id
- `text_edit_hooks.hpp:42`: `using SpanLayerId = std::uint16_t;`
- `text_edit_hooks.hpp:61`: `using DecorationLayerId = std::uint16_t;`
- **Problem 1:** the two ids are interchangeable with each other and with any integer. `te.setLineSpans(decoLayer, ...)` compiles silently.
- **Problem 2:** ids start at 0. So the natural default `SpanLayerId layer = 0;` (used in src/code/highlighter.cpp:34, code_detail.hpp:364/402, tests/core/text_code_toy.hpp:235) addresses whichever layer was created first.
- **House convention:** ids are opaque `enum class`:
  - `TimerId : uint64_t { Invalid = 0 }` (`context.hpp:66`)
  - `MarkerId : uint32_t {}` (`minimap.hpp:23`)
  - `TransientKindId : uint16_t {}` (`transients.hpp:39`)
  - `TextureId { Invalid = 0 }`, `ShaderId { Invalid = 0 }`, `WindowId`
- **Proposed:** `enum class SpanLayerId : std::uint16_t {};` and `enum class DecorationLayerId : std::uint16_t {};`. Optionally start real ids at 1, with `{}` meaning "none", like MarkerId.
- **Later-break:** turning an alias into an enum class breaks every arithmetic use, integer initialisation and comparison in user code.
- **Cost:** 53 mentions in total; about 20 need a `static_cast` inside src/core/text_edit_spans.cpp and text_edit_decorations.cpp. Outside src, 2 tests do arithmetic (`test_text_decorations.cpp:395-396`), and member defaults `= 0` become `{}` (about 6 sites).
- Optional, not proposed for 1.0: the span class (`TextSpan::cls`, `spanClass()` returning `std::uint16_t`) could get the same treatment. But `TextSpan` is an aggregate users build with `{b, e, cls}`, so the churn is higher.

### B3. Dropdown and ComboBox index types: `int` with a -1 sentinel, against the house's `std::optional<std::size_t>`
Current declarations:
- `widgets.hpp:461-462, 476, 487`: `Dropdown& setSelected(int)`, `int selected() const` (-1 = none), `onChange(std::function<void(int)>)`, `Signal<int> changed`
- `combo_box.hpp:97, 100`: `int currentIndex() const` (-1 = none), `setCurrentIndex(int)`
- `combo_box.hpp:109`: `std::vector<int> shownItems() const`
- `combo_box.hpp:111`: `std::optional<int> highlighted() const`. This mixes optional and sentinel inside one class.
- `combo_box.hpp:141, 158`: `Signal<int> itemChosen`

Siblings all use `std::size_t`, with `std::optional<std::size_t>` for "none":
- `TabBar::current()` / `currentChanged` (`tab_bar.hpp:106, 150`)
- `TabView::current()` (`tab_bar.hpp:358`)
- `ItemView::currentIndex()` (`item_view.hpp:328`), the same name ComboBox uses with a different type
- `Splitter::currentHandle()` (`splitter.hpp:130`)
- `TextEdit::currentMatch()` (`text_edit.hpp:666`)

**Proposed:**
- `std::optional<std::size_t> selected()` and `currentIndex()`
- setters take `std::optional<std::size_t>`, so a `size_t` argument still converts and `std::nullopt` clears
- `Signal<std::optional<std::size_t>> changed` for Dropdown (as TabBar's `currentChanged`)
- `Signal<std::size_t> itemChosen`, `std::vector<std::size_t> shownItems()`, `std::optional<std::size_t> highlighted()`

**Later-break:** `if (dd.selected() < 0)`, `items[dd.selected()]`, and every `onChange([](int i){...})` lambda stop compiling. A lambda taking `int` cannot receive an optional.

**Cost:** about 150 sites; more than 90% are tests/core/test_dropdown.cpp and test_combo_box.cpp. Outside tests: dropdown.cpp, combo_box.cpp, color_picker.cpp (mode Dropdown), property_editors.cpp, file_dialog.cpp, examples/data_views (6), game_ui lobby and settings screens (2), theme_switcher (1).

### B4. `Menu::navigateOut` is `Signal<int>` carrying -1 / +1
- `menu.hpp:197, 204`: `Signal<int> navigateOut;` and `onNavigateOut(std::function<void(int)>)`
- The value is a magic -1 (Left on the root) or +1 (Right on an item without a submenu).
- The house has `enum class NavDirection : std::uint8_t { Up, Down, Left, Right }` (`widget.hpp:166`) for exactly this.
- **Proposed:** `Signal<NavDirection> navigateOut`, emitting only Left and Right. If Up/Down must be excluded, use a dedicated `enum class MenuExit { Previous, Next }`.
- **Later-break:** connected `void(int)` lambdas stop compiling.
- **Cost:** 4 in src (menu.cpp, menu_bar.cpp), 5 in tests/core/test_menu.cpp.

### B5. `WorldScreen::pointerButton` has a parameter that does nothing, behind a bare `bool`
- `world_screen.hpp:144`: `void pointerButton(bool down, int button = 0, std::uint64_t pointerId = 0, PointerType type = PointerType::Mouse);`
- `type` is documented as unused (`world_screen.hpp:77`: "pointerButton's `type` is not used"). The implementation does `(void)type;` (`world_screen.cpp:154`).
- Callers pass it anyway, believing it matters: `examples/hud_demo/main.cpp:163,166` and 3 tests. Removing a parameter after 1.0 breaks exactly those callers.
- `bool down` also reads badly at call sites: `s.pointerButton(true, 0, 2)`.
- **Proposed:** `void pointerDown(int button = 0, std::uint64_t pointerId = 0);` and `void pointerUp(int button = 0, std::uint64_t pointerId = 0);`. As an alternative, `pointerButton(PointerAction action, int button, std::uint64_t pointerId)`; `PointerAction` already exists and `send()` uses it. Either way, drop `type`.
- **Cost:** 24 call sites (test_world_screen 17, test_gesture_arbitration 2, test_alloc_world_hud 2, hud_demo 2, game_ui 2).

### B6. `Minimap::centre()`: the only British spelling in a public identifier
- `minimap.hpp:91, 102`: `setView(Vec2 centre, ...)` and `Vec2 centre() const`
- Everywhere else in the API it is "center": `Rect::center()` (`geometry.hpp:58`), `Align::Center` (`widget.hpp:111`), `DockSide::Center`, `VirtualStick::baseCenter()` (`touch_controls.hpp:93`). The parameter name is harmless; the getter is the problem.
- Compass also has the theme part `"centre"` (`minimap.hpp:213, 265`; built-in rule at `themes_builtin.cpp:530`). Theme files key on it, so it is equally frozen.
- **Proposed:** rename the getter to `center()`, the part to `"center"`, and the field `transients.hpp:132 centre` if it is public (another slice).
- **Later-break:** a getter rename breaks callers; a part rename silently un-styles user themes.
- **Cost:** 8 `.centre()` sites; the part name appears in compass.cpp, themes_builtin.cpp and test_theme_file_examples.cpp.

---

## ADDITIVE-LATER

### A1. Bool parameters that would read better as enums or option structs
None of these needs to break: an enum or options overload can be added next to each one. Listed so the controller can weigh them against other slices.
- `findNext(doc, p, from, bool forward = true, bool wrapAround = true, uint64_t budget)` (`text_search.hpp:183`). This is the worst case: two adjacent bools. The sibling `findAll` already takes `FindAllOptions` (`text_search.hpp:139`). A `FindNextOptions` overload is additive; it is also cheap to switch now (22 sites, 19 of them in test_text_search.cpp).
- `ScrollArea::setDirections(bool horizontal, bool vertical)` (`scroll_area.hpp:173`)
- `ColorButton::close(bool commit)` (`color_picker.hpp:329`) and `NumberField::endScrub(bool commit)` (`number_field.hpp:151`). These are consistent with each other and with `editEnded(bool)`.
- `Dialog::addButton(text, int result, bool isDefault = false)` (`dialog.hpp:134`)
- `TextEdit::openFind(bool withReplace = false)` (`text_edit.hpp:648`)
- `Menu::showBelow/showAt(..., bool fromKeyboard = false)`. Dropdown, ColorButton and TextField infer this from `Window::focusVisible()`; Menu makes the caller pass it.
- `formatHexColor(ColorF, bool withAlpha)` (`color_picker.hpp:57`)

### A2. `setXImmediate` against Widget's `Transition` parameter
- `Crosshair::setSpreadImmediate` (`crosshair.hpp:52`), `ValueBar::setValueImmediate` (`hud.hpp:58`) and `Counter::setValueImmediate` (`hud.hpp:124`) use a name suffix.
- Widget uses `setVisible(bool, Transition)` (`widget.hpp:350`) and `remove(Transition)`.
- Adding `setValue(v, Transition)` overloads later is additive; the three `Immediate` methods can stay. Either way, the game slice should pick one style.

### A3. `ComboBox::setText` and `NumberField::setText` / `setPlaceholder` hide non-virtual TextField members
- `combo_box.hpp:117`, `number_field.hpp:156, 158` hide `TextField::setText` / `setPlaceholder` (`text_field.hpp:134, 137`).
- Through a `TextField&` the subclass logic is skipped: the commit baseline, or the number evaluation and the mixed placeholder. The docs say so.
- Fix later by adding a protected virtual hook such as `textSetByCode()` that TextField::setText calls. That is additive.
- Making `setText` itself virtual later could break a user subclass that declared `void setText(std::string)`, so prefer the hook.

### A4. `TextEditPlugin` hooks carry no detail
- `edited(TextEdit&)` and `selectionChanged(TextEdit&)` (`text_edit_hooks.hpp:137-138`) say nothing about what changed. `keyDown` returns a bare `bool`.
- New virtuals with defaults can be added later. But a user who overrides only one overload then hits `-Woverloaded-virtual`, which is fatal under `-Werror`.
- If more data is expected, such as the edit's ranges or the reason for a selection change, a `const EditedInfo&` parameter now would avoid that. Low priority; I did not grade it BREAK-NOW.

### A5. `WorldProjector = std::function<std::optional<Projection>(Vec3)>` (`world_anchor.hpp:37`)
- The return type is an extensible struct, which is good.
- The argument is only the point, so a future per-anchor projector (which anchor, which camera) would need a second setter. That is additive, but it repeats the loadFont pattern on a small scale. Consider a `const ProjectRequest&` parameter only if per-anchor data is likely.

### A6. Missing getters (pure additions)
- `ButtonPrompt::family()`: only `shownFamily()` exists next to `setFamily(optional)`.
- `Counter::prefix()`, `suffix()`, `grouping()`, `reserveDigits()`
- `ValueBar` timing and easing getters
- `Crosshair` arm, gap and maxSpreadGap getters
- `TouchButton` repeat getters
- `Splitter::setOrientation`; Slider has one.

### A7. Clearing the current tab
`TabBar::setCurrent(size_t)` (`tab_bar.hpp:105`) cannot clear `current()`, although `current()` is optional. Changing the parameter to `std::optional<std::size_t>` later is source-compatible, because `size_t` converts.

### A8. `WorldScreen::scroll(Vec2)` has no pointer id
It always uses pointer 0, unlike `pointerMove` and `pointerButton`. A defaulted `pointerId` can be added later.

### A9. Toolbar has no `setTooltip` re-declaration
Every other widget in the slice re-declares it for fluent chains; Toolbar, MenuBar, Spacer and Separator do not.

### A10. Seconds are `float` in some places and `double` in others
- `float`: `ScreenTransition::seconds`, `ValueBar::setTiming`, `Crosshair::kSpreadSeconds`, `Counter::setSeconds`, and `ScrollArea::autoScroll(..., float dtSeconds)`, which matches `Widget::tick(float)`.
- `double`: `ToastOptions::seconds`, `TouchButton::setHold` / `setRepeat`, and every `k*Seconds` in TextField, TextEdit, ScrollArea, Menu and ProgressBar.
- Widening `float` to `double` later is source-compatible; only narrowing warnings would appear. Pick one before writing more game widgets.

### A11. `void` returns that could be `T&`
- `TabBar::insertTab/removeTab/setTab/moveTab`, `TabView::movePage`, `TextDocument::setText` (while `setLineEnding` and `setUndoLimit` are fluent), `Dropdown::open/close` and `ComboBox::open/close` (`Popup::open` and `Dialog::open` return `T&`).
- Changing `void` to `T&` later is non-breaking.

---

## DOC

- **D1.** `world_screen.hpp:77` says `type` is unused. If B5 is not taken, also say so in a comment at the declaration (`:144`), where IDE users will see it.
- **D2.** `touch_controls.hpp:136-138`: if B1 is not taken, the comment should spell out that `label()` here is **not** Widget's accessible name and that `Widget::label()` (reached through a `Widget&`) is.

---

## Other (one line each)

- **O1. Public test diagnostics on TextDocument:** `pieceCount()`, `treeHeight()` and `undoMergeBytesCopied()` (`text_document.hpp:245-252`) are "for counted tests" and are used only by tests (about 29 sites). The house already routes such accessors through `friend struct TestAccess` (`TextEdit::accessValueCopies`, `text_edit.hpp:1014-1017`). Moving them now avoids freezing piece-table vocabulary. If not, they can be kept later as stubs, so this is not graded BREAK-NOW. The `TextEdit::stats()` / `TextEditStats` pattern matches CodeEditor and Highlighter, so it is a deliberate house pattern.
- **O2.** `ButtonPrompt::setLabel` through a `Widget&` skips `refresh()`, so the size does not relayout. This is an implementation gap; a virtual hook on `Widget::setLabel` would fix it.
- **O3. Internal-ish constants exposed:** `TextEdit::kChunkBytes`, `kLayoutCacheLines`, `kWrapBatchLines` and `kFindFrameSteps` (`text_edit.hpp:551-555`) are tuning constants of the implementation. Changing their values is not a source break, but removing them would be. Consider `detail::` if they are not meant to be documented behaviour.
- **O4.** `TextFindBar` exposes its internal children (`findField()`, `replaceField()`, `status()` Label&, `text_edit.hpp:111-114`), and `detail::AnchorSlot` / `detail::WorldScreenRoot` are fully defined in public headers, with public data members on AnchorSlot. They live in `detail::` or behind a Passkey, so this is acceptable, but it freezes the find bar's widget structure if users reach into it.

---

## Conventions observed (for cross-checking slices)

**Setters and getters**
- Setters are `setX(...)` returning `Derived&`. Getters are bare nouns (`text()`, `value()`, `checked()`).
- Booleans: `isOpen()` for popup-like open state (Popup, Dialog, Dropdown, ComboBox, ColorButton). Most other booleans are bare adjectives (`movable()`, `wrap()`, `password()`, `readOnly()`, `editing()`). Some outliers use `is`: `TextEdit::isFolded` and `isLineHidden`. `TextEdit::findOpen()` drops it.
- `has` appears only in `hasFocus()`.

**Fluency and chaining**
- Every built-in widget re-declares `setTooltip` returning its own type. Subclasses re-declare parent setters to keep chains (ComboBox and NumberField re-declare `setSelection`, `selectAll`, `setPlaceholder`; DragLabel re-declares Label's).
- Actions return `void` or `bool`: `open`, `close`, `pop` (bool), `fold` (bool), `findNext` (bool), `copy`, `paste`.

**Signals**
- Public `Signal<...>` members named in the past tense or a past participle: `clicked`, `toggled`, `changed`, `submitted`, `closed`, `finished`, `scrolled`, `moved`, `released`, `pushed`, `popped`, `edited`, `itemChosen`, `committed`, `handleMoved`.
- Also `xChanged` (`selectionChanged`, `valueChanged`, `colorChanged`, `currentChanged`, `sizesChanged`, `modifiedChanged`, `foldsChanged`). Two outliers use other forms: `aboutToOpen` and `contextMenuOpening` / `dragStarting`.
- Each signal has a connector `onX(std::function)` returning `Derived&`, named from the signal: `onChange` for `changed`, `onClick` for `clicked`, `onToggle` for `toggled`, `onSubmit` for `submitted`, `onCommit` for `committed`; `onXChanged` for the `xChanged` signals.
- A value signal is named `changed` unless the base class already uses that name. TextField's `changed(string)` forces `NumberField::valueChanged`. `ColorPicker::colorChanged` follows NumberField's session triplet: editBegun, xChanged, editEnded(bool committed).
- Signals emit for user input only. Setters are documented "emits nothing".

**Indices and ids**
- Indices are `std::size_t`, with `std::optional<std::size_t>` for "none" (the exceptions are covered by B3).
- Opaque ids are `enum class XId : uintN_t` (the exceptions are covered by B2; DockNodeId in another slice is also an alias).

**Ownership**
- Widgets are created by `add<T>` / `push<T>` / `addPage<T>` / `addAnchored<T>`, which return `T&`.
- Adopting an existing widget: `push(Widget&)`, `adoptPage(Widget&, ...)`.
- Internally built children use a `Passkey` nested class (MenuItem, MenuBarItem, TextFindBar, ToolbarOverflow, Toast).
- Cross-widget links are raw pointers that the library nulls on `destroyed`: `DragLabel::target`, `Popup::owner` / `passThrough`, `ToolButton::command`.
- Documents are shared through `shared_ptr` (TextDocument), and so are plug-ins (`shared_ptr<TextEditPlugin>`).
- Popups (lists, pickers, menus) live in the window's overlay, are created on first open, and are nulled through a `ScopedConnection` when they are destroyed.

**Units**
- Layout units for every length; "window layout units" for rects.
- Degrees for headings and bearings (`heading`, `headingDegrees`).
- Seconds, mixed `float` and `double` (A10).
- Optional values: `std::optional<T>` (`setFamily`, `setGamepadStick`, `setCardSize`, `setInsertIndicator`).
- Invalid input such as NaN is ignored: "keeps the last good value".

**Options and enums**
- Aggregate option structs with defaulted members, in brace or designated init: `ToastOptions`, `EditOptions`, `FindAllOptions`, `SearchOptions`, `ScreenTransition`, `WorldAnchor`, `WorldScreenDesc` (mirrors `WindowDesc`), `TabInfo`, `MinimapMarker`, `CompassMarker`, `TextDecoration`, `GutterMarker`. New fields are appended at the end.
- Enums are `enum class`, sometimes with `: std::uint8_t`. Values are PascalCase.
- Most constants are `static constexpr k*`. The exceptions are `Dialog::Rejected` / `Accepted` (`dialog.hpp:103`) and `Widget::npos`. Renaming the Dialog pair to `k*` is possible, but it is a Qt-familiar spelling and I do not recommend the churn.

**Subclass hooks**
- Overridable hooks are `protected virtual` with a documented "runs no user code / must not throw" contract: `reservedInsets`, `measureContent`, `placeContent`, `translatesOnScroll`, `userScrolled`, `offsetRequested`, `focusReturnTarget`, `openChanged`, `dismissByKey`.
