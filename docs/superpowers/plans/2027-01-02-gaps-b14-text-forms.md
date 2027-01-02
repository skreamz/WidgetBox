# Gap batch 14: text, forms and controls — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** close gaps 54 to 63 and 82 to 84: wrapping toggle texts, phone keyboard options and Enter-to-send in TextEdit, a finished-edit signal, max length for screen readers, a number suffix, log lines, slider edits and spoken value, dropdown type-ahead, disabled entries, a wrapping row, whole Korean words, shrink-to-fit text and left-to-right pieces.

**Architecture:** settings on the existing widgets, each off by default, plus one new layout widget (`WrapRow`) and one free function (`keepLeftToRight`). The Korean setting lives on the Context and travels to font providers in `TextOptions`. Nothing existing changes type.

**Tech Stack:** C++26, SDL 3.4.22, Vulkan 1.1+, doctest, CMake/Ninja. No new dependency.

**Spec:** `docs/superpowers/specs/2027-01-01-gaps-b14-text-forms-design.md`

## Global Constraints

- **Existing tests hold.** A task names any test it must edit, and why. Any other failing test is a bug in the change.
- **Off means unchanged:** with the new settings at their defaults every widget measures, draws and reports exactly as before. The only changes without a setting: Escape in a Slider drag, letters on a focused Dropdown, the max length told to screen readers, and a CodeEditor's keyboard options.
- **New struct fields go at the end, with defaults. No new virtual overload of an existing virtual name.**
- **Exact public names:** `setWrap`/`wrap` on `Checkbox`, `Radio`, `Switch`; `TextEdit::{setInputKind, setCapitalization, setAutocorrect, setReturnKey, setEnterSubmits, submitted, appendLine}`; `TextField::committed`/`onCommit`; `AccessInfo::maxLength`; `NumberField::setSuffix`, part "suffix"; `Slider::{editBegun, editEnded, editing, setValueText}`; `Dropdown`/`ComboBox::{setItemEnabled, itemEnabled}`; `TabInfo::enabled`; `ListModel::enabled(row)`, `TreeModel::enabled(item)`, `StringListModel`/`TreeStore::setEnabled`; `WrapRow`; `Context::setKeepKoreanWords`, `TextOptions::keepKoreanWords`; `setShrinkToFit` on `Label` and `Button`; `keepLeftToRight`.
- **Every getter for a setter**, and the `on…` connector for a signal, in the style of the class it is in. Fluent setters return their own class.
- **Every new text the user sees or hears is a `StringId`**, with its English text, its line in `docs/strings-template.strings` and in `examples/editor_shell/assets/fr.strings`.
- **Right to left:** anything new with a place of its own mirrors, and has a test for it.
- **Signals may destroy the widget.** A handler of any new signal may remove, hide or disable its widget; each has a test for removal.
- **No allocation in a steady frame**, and no widget or string per instance for a setting that is off. `widgetbox_hud_bench` stays within 5 % of its value before the batch (2.11 ms mean). `widgetbox_hello_world`'s text section is 15,377,693 bytes in `build-gcc` before it, and `example_hello_world_links_no_text_editor` stays green: no core code outside the editor names `TextEdit`.
- **Android and devices:** implementers never run adb, an emulator or the Android job.
- **No real system access in tests:** no session bus, real display, audio device or the machine's own fonts.
- **CI traps:**
  - no int-to-float conversion without a cast, also in `cond ? 3 : 1`; no `std::map::at` with string_view; no range-for over a member of a temporary; `if constexpr` for constant conditions;
  - no `std::min`/`std::max` of two integer types; `x.template add<T>()` on a dependent object; no return after a switch whose cases all return;
  - no parameter or local with the name of a member of its class or of an enclosing class;
  - no ';' in a doctest test name; no side effect inside a comparison in CHECK; no two SUBCASE groups in a row; `WB_TEST_NOINLINE` on a test subclass's overrides when the file also creates the plain base widget.
- **Documentation.** Each public addition gets a doc comment, and a comment made untrue is corrected by the task that does it. Behaviour changes go in the release-notes list of `docs/superpowers/notes/2026-12-20-v1-gap-audit.md`.
- **Commands.** Build with `cmake --build build-gcc -j10` and check its output before testing (a failed build leaves old test programs that still pass). Test with `env -u DISPLAY -u WAYLAND_DISPLAY -u DBUS_SESSION_BUS_ADDRESS -u AT_SPI_BUS_ADDRESS ctest --test-dir build-gcc -R '<pattern>' --output-on-failure -j10`. A skipped case is reported as skipped. New sources go into the CMake lists in alphabetical place.
- **Examples** carry no helper for anything this batch adds.

## Review Focus

1. **An app removes the field, the slider or its dialog from the new signal** (`committed`, `editEnded`): no later signal, no access to the dead widget. Tests in Tasks 3 and 6.
2. **Every entry is disabled, or the current one is**: arrows, type-ahead, Home/End, Select All and opening the list neither hang nor select anything, and the focus isn't lost. Tests in Tasks 7 and 8.
3. **The text grows after layout** (a larger system text size, another language, a new text) in a shrunk label: it is fitted again, and back to full size when there is room. Tests in Task 11.
4. **The shared line breaker's cached state** in a long TextEdit when the Korean setting changes, or an edit is made inside a Korean word: the lines equal those of a fresh editor. Tests in Task 10.
5. **A wrapping row inside a ScrollArea or a Column that first measures it without a width**: the height is right in the first frame. Tests in Task 9.

---

### Task 1: Checkbox, Radio and Switch text wraps

**Files:**
- Modify: `include/widgetbox/widgets.hpp`, `src/core/toggles.cpp`
- Test: `tests/core/test_toggles.cpp`, `test_controls_mirror.cpp`

**Interfaces (produces):** on each of the three classes `T& setWrap(bool on); bool wrap() const;`

- On: `measure(available)` wraps the text in the width left after the padding, the box or track and the gap, as `Label::setWrap` does, min-content measuring included. The box is centred on the text's first line (never above the content box), and the text starts at the top when it is taller than the box.
- Off: `measure` ignores the available width and the text elides, as today.

- [ ] **Step 1: Write the failing tests:** `"toggles: a wrapped text takes more lines and grows the widget"`, `"the box stands beside the first line"`, `"a one-line wrapped toggle looks as an unwrapped one"` (same draw list), `"a tap on the last line toggles"`, `"a wrapped toggle in a Column and in a Row with minContent"`, each for all three classes; mirrored boxes for two of them.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement** in `detail::Toggle`, with `Switch` passing its track's size.
- [ ] **Step 4: Run** `-R 'toggle|switch|radio|mirror|access'`. Expect PASS.
- [ ] **Step 5: Commit** `feat(widgets): Checkbox, Radio and Switch text can wrap`.

### Task 2: TextEdit: phone keyboard, Enter to send, log lines

**Files:**
- Modify: `include/widgetbox/text_edit.hpp`, `src/core/text_edit.cpp`, `text_edit_detail.hpp`; `include/widgetbox/code/code_editor.hpp` and its source
- Test: `tests/core/test_text_edit.cpp`, `test_text_edit_editing.cpp`, `tests/code/test_code_touch.cpp`

**Interfaces (produces):**

```cpp
TextInputOptions textInputOptions() const override;
TextEdit& setInputKind(TextInputKind kind);              // Password is ignored
TextEdit& setCapitalization(Capitalization c);
TextEdit& setAutocorrect(bool on);
TextEdit& setReturnKey(ReturnKey key);                   // default ReturnKey::Default
TextEdit& setEnterSubmits(bool on);                      // default false
TextEdit& appendLine(std::string_view text);
Signal<> submitted;                                      // read text() for the content
```

- A focused editor sends changed options at once, as TextField does.
- With `enterSubmits`: Enter without modifiers emits `submitted` and inserts nothing, a repeat emits nothing, and it also works read-only; Shift+Enter starts a new line; Enter with other modifiers does what it does today. A plug-in's `keyDown` still comes first, and an open completion list keeps Enter. While composing, Enter belongs to the input method. A phone keyboard's Return arrives as Enter.
- `appendLine(t)` is `appendText("\n" + t)`, or `appendText(t)` while the document is empty, in one edit. The doc says that an empty first line leaves the document empty.
- `CodeEditor` sets autocorrect off and `Capitalization::Off` on the TextEdit it is attached to, unless the app called that setter before; detaching doesn't undo it.

- [ ] **Step 1: Write the failing tests:** one per rule above; `"submitted may remove the editor"`, `"clearing the text in submitted leaves one undo history"`, `"appendLine keeps the bottom, the line limit and the undo history"`, `"a CodeEditor keeps what the app set"`.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `-R 'text|code|ime|keyboard'`. Expect PASS.
- [ ] **Step 5: Commit** `feat(text): TextEdit keyboard options, Enter to send, appendLine`.

### Task 3: A TextField's finished edit

**Files:**
- Modify: `include/widgetbox/text_field.hpp`, `combo_box.hpp`, `number_field.hpp`; `src/core/text_field.cpp`, `combo_box.cpp`, `number_field.cpp`
- Test: `tests/core/test_text_field.cpp`, `test_combo_box.cpp`, `test_number_field.cpp`, `test_text_field_menu.cpp`

**Interfaces (produces):** `Signal<const std::string&> TextField::committed;`, `TextField& onCommit(std::function<void(const std::string&)>)`. ComboBox loses its own `committed` member and keeps its `onCommit` returning `ComboBox&`.

- The baseline is the text at construction, at `setText` and at each commit. Enter emits `committed` (when the text differs) and then `submitted`; a blur emits it from `afterLayout()` of the same update, never while `internalFocusHeld()`.
- An edit undone back to the baseline commits nothing. A read-only field commits nothing. The accessibility SetText commits as an edit without focus does. A field removed from its window doesn't commit, as ComboBox documents.
- ComboBox keeps its own rules (a chosen item, refused custom text) and emits each commit once. NumberField emits it after its session's signals, with the text then shown, only when a typed entry changed the value.
- The library's own fields (find bar, item editors, PropertyGrid, DateField) behave as before.

- [ ] **Step 1: Write the failing tests:** one per rule; `"Enter then blur commits once"`, `"the edit menu is no blur"`, `"committed may remove the field, and submitted then doesn't fire"`, `"a ComboBox commits once"`, `"setText inside committed is the new baseline"`.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement:** TextField owns the baseline and the blur's debt; ComboBox and NumberField use hooks on it in place of their own copies where the rules match.
- [ ] **Step 4: Run** `-R 'field|combo|number|date|find|edit|property|strings'`. Expect PASS.
- [ ] **Step 5: Commit** `feat(text): TextField::committed`.

### Task 4: The max length for screen readers

**Files:**
- Modify: `include/widgetbox/accessibility.hpp`, `strings.hpp`; `src/core/strings.cpp`, `text_field.cpp`, `text_edit.cpp`, `access_tree.cpp` (dump); `src/native/access_snapshot.*`, `access_map*`, `access_atspi.cpp`, `access_mac.mm`, `access_ios.mm`, `access_win32.cpp`, `android.cpp`; `platform/android/app/src/main/java/org/widgetbox/app/WidgetBoxAccessibility.java`
- Test: `tests/core/test_access_widgets_basic.cpp`, `test_access_text_edit.cpp`, `test_strings.cpp`, `tests/native/test_access_map.cpp`, `test_access_map_desktop.cpp`, `test_access_atspi.cpp`

**Interfaces (produces):** `int AccessInfo::maxLength = -1;` (characters; -1: none), set by TextField and TextEdit with a max length, not while read-only. A plural `StringId` with the English "At most {} character" / "At most {} characters".

- Android calls `setMaxTextLength`. AT-SPI, macOS, iOS and UIA append the text to the description, after the widget's own and an invalid reason, through one shared function in `access_map`.
- The bridge speaks with the Context's strings; a language change is told as other texts are.

- [ ] **Step 1: Write the failing tests:** the field in the tree and in the dump, no field when 0 or read-only, the joined description with and without one of the app's, both plural forms, marked strings, and that a changed limit sends NodeChanged.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** The Java, macOS, iOS and Windows parts can't be built by the implementer: keep them to one line each that calls tested code, and say so in the report.
- [ ] **Step 4: Run** `-R 'access|native|strings|text'`. Expect PASS.
- [ ] **Step 5: Commit** `feat(a11y): screen readers hear a field's max length`.

### Task 5: NumberField suffix

**Files:**
- Modify: `include/widgetbox/number_field.hpp`, `src/core/number_field.cpp`, the built-in themes
- Test: `tests/core/test_number_field.cpp`, `test_forms_mirror.cpp`, `test_access_widgets_basic.cpp`

**Interfaces (produces):** `NumberField& setSuffix(std::string s); const std::string& suffix() const;`, style part "suffix" (textMuted, 6 between it and the number), appended after the existing parts.

- Drawn at the layout's end, in reserved room, with the prefix's rules: shown while mixed and while typing, not hit-tested as text, scrubbed like the rest of the field. The description starts with it, then the app's own.
- A paste of "12 px" keeps "12", as today.

- [ ] **Step 1: Write the failing tests:** room and place left to right and right to left, with a prefix too; measure; the fill part keeps to the text box; text, copy and value without it; the description; `"percent"` typed over a selection.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `-R 'number|mirror|theme|access'`. Expect PASS.
- [ ] **Step 5: Commit** `feat(widgets): NumberField suffix`.

### Task 6: Slider edits and spoken value

**Files:**
- Modify: `include/widgetbox/widgets.hpp`, `src/core/range_widgets.cpp`
- Test: `tests/core/test_range.cpp`, `test_access_widgets_basic.cpp`, `test_gesture_arbitration.cpp`

**Interfaces (produces):**

```cpp
bool editing() const;
Slider& setValueText(std::function<std::string(float)> text);   // null: the default number
Signal<> editBegun;
Signal<bool> editEnded;                                          // false: Escape put the old value back
Slider& onEditBegun(std::function<void()> fn);
Slider& onEditEnded(std::function<void(bool)> fn);
```

- A press that is taken emits `editBegun`, then `changed` if the value moves, and its release or Cancel `editEnded(true)`, also when nothing changed. A key, pad or screen reader step is one edit only when it changes the value.
- Escape or the pad's Back during a drag (`cancelPointerGesture`) restores the value (`changed` if it differs), emits `editEnded(false)` and is consumed; the rest of that press does nothing.
- A lost capture (hidden, disabled, another window) owes `editEnded(true)` from `afterLayout()`, as NumberField does; nothing when the slider is being destroyed.
- `setValueText` runs when the tree describes the slider. If it throws, the exception leaves `Context::update()` and the tree stays usable.
- The library's own sliders (ColorPicker) behave as before.

- [ ] **Step 1: Write the failing tests:** one per rule; `"editEnded may remove the slider"`, `"editBegun may remove the slider"`, `"Escape in a dialog's slider keeps the dialog"`, `"two pointers make one edit"`, `"setValue inside changed during a drag"`.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `-R 'range|slider|color|gesture|access|dialog'`. Expect PASS.
- [ ] **Step 5: Commit** `feat(widgets): Slider reports whole edits and has a spoken value`.

### Task 7: Dropdown type-ahead, and disabled entries in Dropdown, ComboBox and tabs

**Files:**
- Modify: `include/widgetbox/widgets.hpp`, `combo_box.hpp`, `tab_bar.hpp`; `src/core/dropdown.cpp`, `combo_box.cpp`, `tab_bar.cpp`, `tab_view.cpp`; the type-ahead rules move from `src/core/item_view.cpp` to a shared internal header
- Test: `tests/core/test_dropdown.cpp`, `test_combo_box.cpp`, `test_tab_bar.cpp`, `test_tabs_mirror.cpp`, `test_access_widgets_chrome.cpp`

**Interfaces (produces):** `Dropdown& setItemEnabled(std::size_t index, bool on); bool itemEnabled(std::size_t index) const;` (an index outside: ignored, false), the same on ComboBox; `bool TabInfo::enabled = true;` as its last field.

- Type-ahead: the item views' rules (prefix within the same time, one letter repeated cycles). In the open list it moves the focus; closed and focused it opens the list with the focus on the match, and with no match does nothing and leaves the key unused. It emits no `changed`.
- A disabled entry: `WidgetState::Disabled`, told to screen readers, not choosable by pointer, key or action. Lists skip it for arrows, Home/End, pages and type-ahead. Opening puts the focus on the selected entry if enabled, else the next enabled one, else the list's own area, where Escape still closes it.
- ComboBox's filter still shows disabled matches. Typing a disabled entry's text with custom text off reverts it as an unknown text.
- Tabs: a disabled tab can't be selected, closed, renamed or dragged, but others can be moved past it; keys and the shoulder buttons skip it; its overflow menu item is disabled. Removing the current tab picks the next enabled one, else the previous enabled one, else none. `setTab` changing `enabled` keeps the current tab. A tab disabled during its own drag ends the drag without `tabMoved`.
- `setItems` enables everything. An open list follows `setItemEnabled` at once.

- [ ] **Step 1: Write the failing tests:** one per rule; `"all entries disabled"` for each of the three; `"the current tab is disabled, arrows go on from it"`, `"type-ahead passes over a disabled entry"`, `"a closed Dropdown opens at the letter"`.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `-R 'dropdown|combo|tab|dock|color|item_view|access'`. Expect PASS.
- [ ] **Step 5: Commit** `feat(widgets): Dropdown type-ahead and disabled entries`.

### Task 8: Disabled rows in lists, grids, trees and tables

**Files:**
- Modify: `include/widgetbox/item_model.hpp`, `item_view.hpp`, `list_view.hpp`, `grid_view.hpp`, `tree_view.hpp`, `table_view.hpp`; `src/core/item_model.cpp`, `item_view.cpp`, `item_editor.cpp`, `item_view_model.cpp`, `tree_view.cpp`, `table_view.cpp`, `grid_view.cpp`
- Test: `tests/core/test_item_view_input.cpp`, `test_item_view_drag.cpp`, `test_item_edit.cpp`, `test_list_view.cpp`, `test_grid_view.cpp`, `test_tree_view.cpp`, `test_table_view.cpp`, `test_item_model.cpp`, `test_access_views.cpp`, `tests/alloc`

**Interfaces (produces):**

```cpp
virtual bool ListModel::enabled(std::size_t row) const;      // default true
virtual bool TreeModel::enabled(ItemKey item) const;         // default true
StringListModel& StringListModel::setEnabled(std::size_t row, bool on);   // emits rowsChanged
void TreeStore::setEnabled(ItemKey item, bool on);                        // emits itemChanged
bool ItemView::itemEnabled(std::size_t index) const;                      // public: asks the model
```

- StringListModel's flags shift with its inserts, removals and moves, and cost nothing until one is set.
- The user can't select, toggle, activate, edit, drag or drop onto a disabled row. Arrows, pages and Home/End land on the nearest enabled row past it, else before it, else don't move. Shift ranges and Select All leave disabled rows out, also of the stored ranges. A sort or move keeps the state with the data.
- A click on one still focuses the view and clears nothing. A right-click opens the menu as on empty space. A tree's disabled item opens and closes, by arrow and Left/Right; its children are enabled.
- `setSelection` and `setCurrent` by the app still take one. A selected row that becomes disabled stays selected; an open editor in it is cancelled.
- The row is drawn and described with Disabled; a delegate's widgets are disabled with it. It is asked when a row is bound and when `rowsChanged` names it, and by Select All for each row.

- [ ] **Step 1: Write the failing tests:** one per rule, for a list, and for the other three where their code differs; `"all rows disabled"`, `"100000 rows, Select All with one disabled, two ranges"`, `"a scroll with disabled rows allocates nothing"`.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `-R 'item|list|grid|tree|table|property|file_dialog|access|alloc'`. Expect PASS.
- [ ] **Step 5: Commit** `feat(views): single rows can be disabled`.

### Task 9: WrapRow

**Files:**
- Create: `include/widgetbox/wrap_row.hpp`, `src/core/wrap_row.cpp`, `tests/core/test_wrap_row.cpp`
- Modify: `include/widgetbox/widgetbox.hpp`, the CMake lists, `tests/core/test_umbrella.cpp`

**Interfaces (produces):** `class WrapRow : public Widget` with `setSpacing(float)` (default 8), `setLineSpacing(float)` (default: as the spacing, until set), `setPadding(Insets)`, `setMainAlign(MainAlign)`, `int lineCount() const`; not hit-test visible; no accessibility role.

- A child goes on the line while its width, margins included, fits; each line holds at least one. Its width is its measured one at the row's inner width, so a wider child gets that width and may wrap. Stretch weights share what is left in their own line. Hidden children take no room. A line is as tall as its tallest child at its final width.
- `measure` at a finite width gives the widest line and the height at that width; at an infinite or NaN width one line; with min-content the widest child.
- `BoxLayout`'s rules hold for margins, `preferred`, `minSize`, `maxSize`, aspect ratio, `crossAlign` and pixel snapping; use its code where it can be shared.

- [ ] **Step 1: Write the failing tests:** one per rule; `"its height is right in the first frame"` in a ScrollArea, a Column, a Row with stretch and a Panel; `"a width that fits exactly stays on one line"` at scales 1, 1.25 and 1.5; `"resizing keeps the order"`; right to left; `"a steady frame allocates nothing"`.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `-R 'wrap_row|layout|flow|umbrella|alloc'`. Expect PASS.
- [ ] **Step 5: Commit** `feat(layout): WrapRow`.

### Task 10: Whole Korean words

**Files:**
- Modify: `include/widgetbox/font.hpp`, `context.hpp`, `detail/text_layout.hpp`, `detail/unicode_text.hpp`; `src/core/line_break.cpp`, `text_layout.cpp`, `rich_layout.cpp`, `font_provider.cpp`, `mono_test_font.cpp`, `text_edit_layout.cpp`, `widget_text.cpp`, `text_cache.cpp`, `context.cpp`, `src/text/layout.cpp`, `font_system.cpp`
- Test: `tests/core/test_line_break.cpp`, `test_text_wrap.cpp`, `test_rich_text.cpp`, `tests/text/test_text_layout.cpp`

**Interfaces (produces):** `bool TextOptions::keepKoreanWords = false;` (last field); `void Context::setKeepKoreanWords(bool on); bool keepKoreanWords() const;`

- On, the classes H2, H3, JL, JV and JT break as AL does, so Korean with Latin letters, digits and closing signs stays together by the existing rules. Chinese characters, kana and everything else break as before. A word longer than the line is cut between characters.
- The setting is part of `LineBreakState`'s inputs, not of its value; every layout cache that depends on it is dropped when it changes, and all windows are laid out again.
- Every library call that wraps passes the Context's setting. The Unicode test file still passes with the setting off.

- [ ] **Step 1: Write the failing tests:** `"Korean words stay whole"`, `"a particle stays with a Latin word and a number"`, `"Korean beside Chinese and Japanese"`, `"a word longer than the line"`, `"switching it lays labels, rich text, toggles and editors out again"`, `"an edit inside a Korean word equals a fresh editor"` (random edits), `"a provider that wraps another passes it on"`.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the whole no-GPU suite. Expect PASS.
- [ ] **Step 5: Commit** `feat(text): Korean words can be kept whole`.

### Task 11: Shrink to fit

**Files:**
- Modify: `include/widgetbox/widgets.hpp`, `src/core/label.cpp`, `widgets.cpp` (Button), `widget_text.hpp`, `widget_text.cpp`, `rich_layout.cpp`
- Test: `tests/core/test_widgets.cpp`, `test_button.cpp`, `test_rich_text.cpp`, `tests/text/test_widget_text_label.cpp`, `tests/alloc`

**Interfaces (produces):** `setShrinkToFit(float leastSize); float shrinkToFit() const;` on `Label` and `Button` (0, a negative value or NaN: off).

- `measure` is unchanged. At paint, when the full size doesn't fit the content box, the largest size that fits is used, from the style's size down in steps of 0.5 to the least size. The least size grows with the user's text size as the font does; one above the style's size does nothing.
- "Fits": one line, or the lines of an unwrapped text, within the width; wrapped, all lines within the height, `maxLines` kept, and no word cut. At the least size the text elides, wraps or is cut as set.
- The text stays centred down as today, with the same alignment across. Rich text scales every size, inline prompts and images by one factor. Outlines and shadows keep their width.
- The found size is kept until the box, text, style, scale, strings or fonts change; finding it takes at most 8 layouts (a binary search). A steady frame allocates nothing, and a box that changes each frame doesn't flicker between two sizes at one width.
- Tooltips for elided text and the accessibility name don't change.

- [ ] **Step 1: Write the failing tests:** one per rule; `"more room brings the full size back"`, `"a larger text size fits again"`, `"a longer text fits again"`, `"a Button with an icon and a trailing child"`, `"at the least size it elides"`, `"a zero-width box"`; with Inter as well as the test font.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `-R 'label|button|rich|text|alloc|hud'`. Expect PASS.
- [ ] **Step 5: Commit** `feat(text): labels and buttons can shrink their text to fit`.

### Task 12: keepLeftToRight

**Files:**
- Modify: `include/widgetbox/text.hpp` or the core header that holds `TextDirection` (it must not need the text library), and a core source beside `bidi.cpp`
- Test: `tests/core/test_bidi.cpp`, `tests/text/test_bidi_layout.cpp`

**Interfaces (produces):** `std::string keepLeftToRight(std::string_view text);`

- Each non-empty line is put between U+2066 and U+2069; line breaks stay outside, an empty text stays empty. Isolates left open in a line are closed, and closing marks without an opening are dropped, so the text can't leak.

- [ ] **Step 1: Write the failing tests:** `"+2 in an Arabic sentence"`, `"a sum keeps its order"`, `"a phone number"`, `"two lines"`, `"unbalanced marks"`, and that the marks take no width and draw nothing, in both directions of the paragraph.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `-R 'bidi|line_break|rich'`. Expect PASS.
- [ ] **Step 5: Commit** `feat(text): keepLeftToRight`.

### Task 13: The examples

**Files:**
- Modify: `examples/code_ide/main.cpp`, `examples/editor_shell/main.cpp`, `examples/scene_editor/core/editor.cpp`, `scene_view.cpp`, `examples/game_ui/core/screens/chat_panel.cpp`, and their tests where a name changes

- The four logs use `appendLine`; the empty-document tests go. scene_view's text fields use `committed`; the shared flag goes. Look through every example for a slider, log or field that works round something this batch adds, and move it. Nothing is added only to show a feature.

- [ ] **Step 1: Make the changes.** The texts shown stay the same.
- [ ] **Step 2: Run** the example tests: `env -u DBUS_SESSION_BUS_ADDRESS -u AT_SPI_BUS_ADDRESS ctest --test-dir build-gcc -R 'example_|game_ui|scene_editor|editor_shell|code_ide' --output-on-failure -j5`. Expect PASS.
- [ ] **Step 3: Commit** `refactor(examples): use batch 14's API`.

### Task 14: Guides and notes

**Files:**
- Modify: `docs/guides/editing-widgets.md`, `text-edit.md`, `layout.md`, `languages.md`, `accessibility.md`, `mobile.md`, `code.md`, `theming.md` (the part), `README.md` where it lists widgets; the release-notes list and hardware checklist in `docs/superpowers/notes/2026-12-20-v1-gap-audit.md`; `docs/superpowers/notes/2026-12-31-v1-final-gap-audit.md` (gaps done; type-ahead outside A to Z into "Not decided")
- Test: `tests/core/test_languages_guide.cpp`

- The languages guide gets Korean words in "Where lines break", and a section on sums, scores and phone numbers in right-to-left text: when `keepLeftToRight` is needed and when `setTextDirection` is enough. Its samples are in the guide's test.
- The guide on fitting text says to prefer wrapping and when shrinking suits, as small text is hard to read. The mobile guide says that SDL can't show the Return key's label.

- [ ] **Step 1: Write the texts** in plain, short sentences, and compile every sample.
- [ ] **Step 2: Run** `cmake --build build-ci-docs --target widgetbox_docs_check` and `-R 'guide|docs'`. Expect PASS.
- [ ] **Step 3: Commit** `docs: guides and notes for batch 14`.

---

## After the last task (the controller)

The whole-branch review, its fix wave, then: both Release jobs, libc++, nocode, TSan, shaders, docs and Wine through the local CI runner; ASan/UBSan (also searching its log for "runtime error"); GPU suites on NVIDIA, AMD and lavapipe; Android normal and extended; `hud_bench` and the size of `widgetbox_hello_world`. Then ask the user about the merge.
