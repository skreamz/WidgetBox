# Gap batch 11c: mirrored layout — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** close gap 34: one call lays a window, or a part of it, out from the right, and everything drawn, clicked, typed and read aloud agrees.

**Architecture:** a direction is inherited as a theme is (through `themeSource()`). Each container and widget works out its places as today, then reflects them inside its own box with one shared helper; painting and hit-testing use the same reflected rectangle. Keys and sideways movements are turned into "towards the start" or "towards the end" where they enter a widget, so the logic behind them stays as it is. Offsets, indices and saved values count from the start and never change with the direction.

**Tech Stack:** C++26, doctest, CMake/Ninja. No new dependency.

**Spec:** `docs/superpowers/specs/2026-12-29-gaps-b11c-mirroring-design.md`

## Global Constraints

- **Left to right is unchanged:** with nothing set, every place, size, key and draw list is as before, and existing tests pass unchanged. A task names any test it must edit and why.
- **No measurable cost:** `widgetbox_hud_bench` stays within 5 % of its value before the batch, and frames that allocate nothing today still do.
- **Meaning (spec section 2):** `Start`, `End`, margins, padding and offsets follow the direction. `Placement::Left`, `Edge::Left`, `NavDirection::Left`, `SlideFrom::Left` and swipes are real sides. The safe area, window edges and pointer positions are never mirrored. `DockSide::Left` in `DockLayout` means "before".
- **Reflect once:** a rectangle is worked out in left-to-right terms and reflected at the end, in the one function that both painting and hit-testing call. No widget reflects a rectangle that its parent has already reflected.
- **What is not mirrored (spec section 5):** the code editor, the order inside paths, numbers and times, a `Counter`'s digits, the colour area and strips, compass, minimap, crosshair, world markers, touch controls, `Canvas` places unless asked, pictures and icons unless flagged, a tick mark's shape, shadows' offsets, `translate-x` in themes.
- **Exact public names:** `LayoutDirection` (`LeftToRight`, `RightToLeft`), `setLayoutDirection`, `layoutDirection`, `languageDirection`, `Widget::mirrored(Rect)`, `Canvas::setMirrored`, `Placement::Start/End`, `SlideFrom::Start/End`, `TextField::setTextAlign`.
- **New enum values and struct fields go at the end.** No new virtual overload of an existing virtual name.
- **Every widget task ends in the mirror test:** the task takes its widgets off the "not yet" list of `tests/core/test_mirror.cpp`. That list is empty after Task 13.
- **No real system access in tests:** no session bus, display, audio device or the machine's own fonts.
- **Android and devices:** implementers never run adb, an emulator or the Android job.
- **CI traps:**
  - no int-to-float conversion without a cast, also not in `b ? 3 : 6` or in `pair<float, float>{0, 0}`; no `std::map::at` with string_view; no range-for over a member of a temporary; `if constexpr` for constant conditions;
  - no `std::min`/`std::max` of two integer types; `x.template add<T>()` on a dependent object;
  - no parameter or local with the name of a member of its class **or of an enclosing class** (MSVC C4458, clang -Wshadow);
  - no ';' in a doctest test name; non-ASCII text in tests as escapes; a test that presses Ctrl shortcuts calls `ctx.setAppleModifiers(false)`; a test that writes files uses a folder of its own process.
- **Documentation.** Each public addition gets a doc comment. A comment that says "left" and now means "start" is corrected by the task that changes it. Behaviour changes go in the release-notes list of `docs/superpowers/notes/2026-12-20-v1-gap-audit.md`.
- **Commands.** Build with `cmake --build build-gcc -j10` and check its output before testing (a failed build leaves old test programs that still pass). Test with `ctest --test-dir build-gcc -R '<pattern>' --output-on-failure -j10`. New sources go into the CMake lists in alphabetical place.
- **Examples** carry no helper for anything this batch adds.

## Review Focus

1. **Content too wide for its box**: a Row, a label, a button's text or a toolbar that overflows in a right-to-left window loses its *end*, at the left, and never its start. Tests in Tasks 2, 3 and 10.
2. **An app's own widget that knows nothing of this**: it is placed right, draws as before, and its clicks land where it draws. One that calls `mirrored()` works both ways. Test in Task 1.
3. **Fractional scales** (1.25, 1.5) and odd window widths: lines stay one pixel wide, neighbours neither gap nor overlap, text stays sharp. Test in Task 2, and in Task 13 over every widget.
4. **A window resized while mirrored**: the scroll offset, the selection and open popups stay with their content, which now hangs from the right edge. Tests in Tasks 4, 5 and 7.
5. **A theme with uneven padding, or one reloaded while mirrored**: the padding's `left` is at the starting side in every widget and part. Test in Task 3.

---

### Task 1: The setting, the helper and the mirror test

**Files:**
- Modify: `include/widgetbox/widget.hpp`, `src/core/widget.cpp`, `include/widgetbox/context.hpp`, `src/core/context.cpp`, `include/widgetbox/strings.hpp`, `src/core/strings.cpp`
- Create: `src/core/mirror.hpp`, `tests/core/test_layout_direction.cpp`, `tests/core/mirror_stage.hpp`, `tests/core/test_mirror.cpp`

**Interfaces (produces), public:**

```cpp
enum class LayoutDirection : std::uint8_t { LeftToRight, RightToLeft };   // widget.hpp
void Context::setLayoutDirection(LayoutDirection d);
LayoutDirection Context::layoutDirection() const;
Widget& Widget::setLayoutDirection(std::optional<LayoutDirection> d);     // nullopt: inherited again
LayoutDirection Widget::layoutDirection() const;                          // the one in force
Rect Widget::mirrored(Rect r) const;   // r (window coordinates) reflected inside bounds(); unchanged left to right
LayoutDirection languageDirection(std::string_view language);             // strings.hpp: "ar-EG", "he", "az-Arab"
```

**Internal, in `src/core/mirror.hpp`, `wb::detail`:**

```cpp
bool rtl(const Widget& w);
inline Rect mirrorIn(Rect box, Rect r) { return {2 * box.x + box.w - r.x - r.w, r.y, r.w, r.h}; }
Rect mirrorIf(bool on, Rect box, Rect r);
Insets sided(Insets i, bool on);            // left and right exchanged
Align sided(Align a, bool on);              // Start and End exchanged; Center and Fill kept
Key sided(Key k, bool on);                  // Left and Right exchanged, others kept
GamepadButton sided(GamepadButton b, bool on);   // D-pad left/right and the two shoulders exchanged
```

- [ ] **Step 1: Write the failing tests** in `test_layout_direction.cpp`:
  - `"the direction is inherited"`: context, subtree, unset again; a popup, menu and tooltip follow the widget they belong to; a widget outside a Context is left to right; a move to another parent takes the new parent's.
  - `"a change lays out again"`: each window for the Context's, the subtree for a widget's, with a redraw; setting the same value does nothing; with nothing ever set, `layoutDirection()` walks no parents (counted).
  - `"setStrings does not change the direction"`.
  - `"languageDirection"`: ar, he, iw, fa, ur, yi, ps, sd, ug, dv, ckb, syr right to left, in any case and with a region; a script subtag decides first (`az-Arab`, `pa-Arab`, `ks-Deva`); en, "", nonsense left to right.
  - `"a custom widget"`: one that ignores the direction is placed, drawn and clicked as before inside its box; one that uses `mirrored()` draws and is hit at the reflected place.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Follow `setTheme` and `fixedTextSizeChanged` for the walk, the reparent check and the relayout, without re-resolving styles. The Context keeps whether anything was ever set; until then `layoutDirection()` returns at once.
- [ ] **Step 4: Write the mirror test.** `mirror_stage.hpp` lays a scenario out in both directions in a window 640 wide and compares, each reflected in the window: every visible widget's `bounds()`, every accessibility node's rectangle, and the boxes of what is drawn. A drawn box is one connected piece of the draw list's triangles; the glyphs of one run count as one box; tolerance 0.02. A failure names the widget and both boxes. It also takes a list of points and compares what a press, a drag and a wheel at the reflected point do (the scenario's own state as a string). `test_mirror.cpp` finds the widget classes in `WB_INCLUDE_DIR` as `test_marked_language.cpp` does: each needs a scenario, a line in `kNotMirrored` with its reason (spec section 5), or a line in `kNotYet` with its task number. It starts with a scenario for a `Panel` and with the rest in `kNotYet`.
- [ ] **Step 5: Run** `ctest --test-dir build-gcc -R 'direction|mirror|popup|theme' --output-on-failure -j10`. Expect PASS.
- [ ] **Step 6: Commit** `feat(core): a layout direction, inherited as a theme is`.

### Task 2: Containers and the splitter

**Files:**
- Modify: `src/core/layout.cpp`, `src/core/layout_detail.hpp`, `src/core/flow_grid.cpp`, `src/core/splitter.cpp`, `include/widgetbox/layout.hpp`, `include/widgetbox/splitter.hpp`
- Test: `tests/core/test_layout_mirror.cpp` (new), `test_mirror.cpp`

**Interfaces (produces):** `Canvas& Canvas::setMirrored(bool)`, `bool Canvas::mirrorsPlaces() const` (named apart from `Widget::mirrored`). `arrangeCanvasChild(Widget&, Rect, bool mirror)`; touch controls always pass false. A widget with children of its own calls `arrangeBoxChildren` as before: it reflects inside `inner` by `self`'s direction, so the caller passes `inner` already inset by `sided` padding.

- [ ] **Step 1: Write the failing tests:**
  - Row, Column, Grid, FlowGrid and Panel against the reflected left-to-right layout over 500 random trees: margins, padding, stretch, limits, spans, `MainAlign`, `crossAlign`, aspect ratio, `minContent`, hidden children, nested directions.
  - `"what does not fit is lost at the end"`: a Row wider than its box keeps its first child at the right edge.
  - `"a canvas keeps its places"`: until `setMirrored(true)`, with anchors, offsets and the safe area (which stays the screen's).
  - `"lines stay sharp"`: a row of bordered panels at scales 1, 1.25 and 1.5 and window widths 640 to 643: each border as many pixels wide as left to right, no gap or overlap between neighbours.
  - `"a splitter mirrors"`: the first pane at the right; drag, arrow keys, double click, collapse and limits; a saved position loads in the other direction as the same sizes.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Reflect the finished child rectangle just before `arrangeCached`. A vertical splitter needs only its panes' own content mirrored.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'layout|grid|canvas|splitter|panel|mirror|touch' --output-on-failure -j10`. Expect PASS.
- [ ] **Step 5: Commit** `feat(layout): rows, grids and splitters from the right`.

### Task 3: Labels, text and the basic controls

**Files:**
- Modify: `src/core/widget_text.cpp/.hpp`, `src/core/label.cpp`, `src/core/rich_text.cpp` (its caller of `rich_layout`), `src/core/widgets.cpp`, `src/core/toggles.cpp`, `src/core/range_widgets.cpp`, `src/core/hud.cpp`, `src/core/button_prompt.cpp`, `src/core/button_group.cpp`, `src/core/named_button.hpp`, `include/widgetbox/widgets.hpp`, `command.hpp`, `hud.hpp`, `font.hpp` and `widget.hpp` (comments on `Align`)
- Test: `tests/core/test_controls_mirror.cpp` (new), `test_mirror.cpp`

**Interfaces (produces):** `bool Icon::mirrored = false` (last field) and `Image& Image::setMirrored(bool)`: flipped left to right in a right-to-left layout. `Image::mirrorsPicture()` reads it. `ValueBar::fillFrom()` becomes the edge in force; unset it is the starting side. Paint helpers take the physical `Align` through `detail::sided`; `TextOptions::align` handed to a FontProvider is always physical, so app providers need no change.

- [ ] **Step 1: Write the failing tests:**
  - `"text starts where the layout starts"`: English, Hebrew and mixed text in a Label, a wrapped one, rich text, `TextSpec` and `measureText`, in both directions with each `Align`; "-5" and "12/30" keep their order; an ellipsis stands where the paragraph's direction puts it.
  - `"what does not fit is lost at the end"` for a label and a button.
  - `"uneven padding"`: a theme with padding 20 left and 4 right, for Button, Checkbox, Slider and a part, and reloaded while mirrored.
  - `"a mirrored slider"`: click, drag, wheel, Left raises, Right lowers, Home and End, D-pad with repeat; vertical unchanged; the same for the switch's knob drag.
  - `"a bar fills from the start"`, unless `setFillFrom` was called, also for its delayed part; a Counter keeps its last digit's place and rolls the same way.
  - `"arrows flip only when asked"`: `Icon::mirrored` in a Button and ToolButton, `Image::setMirrored` with a uv part, and skins that stay.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'label|text api|button|toggle|switch|slider|range|hud|bar|counter|image|rich|mirror' --output-on-failure -j10`. Expect PASS.
- [ ] **Step 5: Commit** `feat(widgets): labels and basic controls from the right`.

### Task 4: Scrolling

**Files:**
- Modify: `src/core/scroll_area.cpp`, `include/widgetbox/scroll_area.hpp`, `src/core/test_driver.cpp` (if it reads offsets)
- Test: `tests/core/test_scroll_mirror.cpp` (new), `test_mirror.cpp`

**Interfaces (produces):**
- `scrollOffset()`, `scrollTo`, `setScrollOffset`, `overscroll()` and the `scrolled` signal count from the starting side in x.
- Protected `Rect ScrollArea::contentBox() const`: where the content stands now in window coordinates, overscroll included. Left to right it is `contentViewport()`'s corner less `placementOffset()`. Subclasses place their content by it (Tasks 7 to 9). `placementOffset()` keeps its meaning, from the start.

- [ ] **Step 1: Write the failing tests:**
  - `"offset 0 shows the start"`: at the right; `scrollToChild`, reveals with each `RevealAlign`, smooth scrolling and page keys.
  - `"input goes the way it points"`: a horizontal wheel, arrow keys, D-pad, touch pan, fling, bounce and stretch, auto-scroll at an edge, the thumb and the track; the content follows the finger.
  - `"the vertical bar is at the left"`: with its gutter, one-sided and on both sides; the horizontal bar's thumb starts at the right and leaves the corner free on the correct side.
  - `"a resize keeps the start"`: the offset, and what is seen at the right edge, when the area, the content or both change width; children moved without layout (`translateChildren`) end where a fresh layout puts them, after 300 random scrolls and resizes.
  - `"scroll areas of two directions, one in the other"`: chaining of wheel and pan at the ends.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Turn a movement in x into one from the start where it comes in (wheel, pan, fling velocity, auto-scroll, thumb), and back only in `contentBox()` and the bars.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'scroll|gutter|reveal|refresh|keyboard avoid|driver|mirror' --output-on-failure -j10`. Expect PASS.
- [ ] **Step 5: Commit** `feat(scroll): sideways scrolling counts from the start`.

### Task 5: Popups and menus

**Files:**
- Modify: `include/widgetbox/popup.hpp`, `src/core/popup.cpp`, `src/core/menu.cpp`, `src/core/menu_bar.cpp`, `src/core/menu_detail.hpp`, `src/core/drag_drop.cpp` (the badge at the pointer)
- Test: `tests/core/test_popup_mirror.cpp` (new), `test_mirror.cpp`

**Interfaces (produces):** `Placement::Start`, `Placement::End`, resolved to a side when the popup is placed. A submenu's default is `End`.

- [ ] **Step 1: Write the failing tests:**
  - each `Placement` with each `Align`, room or none (the flip goes to the other side), at both window edges; a popup at a point (context menu) opens towards the end; tooltips.
  - `"a mirrored menu"`: icons, labels, shortcuts and arrows; a shortcut's text keeps its order ("Ctrl+S"); submenus three deep, opened and closed by Left and Right as they point; the safe triangle towards a submenu; the menu bar's arrows from one menu to the next and its overflow.
  - `"a popup stays with its anchor"`: on a resize and a scroll while mirrored; a right-to-left part in a left-to-right window and the reverse.
  - `"switching with a menu open"`: a submenu open; it is placed again on the other side, keyboard focus and the marked item kept.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'popup|menu|tooltip|drag|overlay|mirror' --output-on-failure -j10`. Expect PASS.
- [ ] **Step 5: Commit** `feat(popup): menus and popups open towards the end`.

### Task 6: Text fields

**Files:**
- Modify: `include/widgetbox/text_field.hpp`, `src/core/text_field.cpp`, `number_field.cpp`, `combo_box.cpp`, `dropdown.cpp`, `touch_selection.cpp`
- Test: `tests/core/test_text_field_mirror.cpp` (new), `test_mirror.cpp`

**Interfaces (produces):** `TextField& TextField::setTextAlign(Align)`, `Align textAlign() const`: `Start` by default, `Fill` counts as `Start`; it applies while the text is narrower than the field, the placeholder included. A wider text scrolls to its caret and rests with the start of its paragraph shown.

- [ ] **Step 1: Write the failing tests:**
  - `"a field aligns its text"`: each `Align`, both directions, for text, placeholder, input-method text and a password; the caret, selection boxes, clicks on both halves of every glyph, drags, the drop caret and the touch handles follow; an empty centred field shows its caret in the centre.
  - `"typing across the field's width"`: from narrower to wider and back, for each `Align` and paragraph direction: the caret stays inside and the text never jumps by more than the typed glyph.
  - `"arrow keys still point"`: Left and Right move the caret on screen as in batch 11b, whatever the layout.
  - NumberField: buttons and prefix on their mirrored sides, the number left to right; dragging its label to the right raises the value in both directions. ComboBox and Dropdown: arrow, icon and list.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** One shift for alignment, added to the field's scroll in the one place that turns text x into window x.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'field|caret|number|combo|dropdown|ime|touch selection|property|mirror' --output-on-failure -j10`. Expect PASS.
- [ ] **Step 5: Commit** `feat(text): fields align their text, and mirror`.

### Task 7: The text editor

**Files:**
- Modify: `src/core/text_edit_layout.cpp`, `text_edit.cpp`, `text_edit_gutter.cpp`, `text_edit_folding.cpp`, `text_edit_decorations.cpp`, `text_edit_popups.cpp`, `text_edit_detail.hpp`, `src/core/text_find_bar.cpp`, `include/widgetbox/text_edit.hpp`, `src/code/code_editor.cpp`
- Test: `tests/core/test_text_edit_mirror.cpp` (new), `tests/code/test_code_direction.cpp`, `test_mirror.cpp`

**Interfaces (produces):** internal `float TextEdit::Impl::rowX(const LineLayout&, std::uint32_t sub)`: the window x where a row's own x 0 stands. It replaces every `o.x +` on a row and every `w.x - o.x`. Right to left it is the content box's right edge less padding less the row's width. `CodeEditor` sets itself to `LeftToRight`, so its gutter, scrollbar, find bar and popups stay.

- [ ] **Step 1: Write the failing tests:**
  - `"a mirrored editor is the plain one, row by row at the right"`: against a slow reference that lays each row out alone and puts it at the right edge. 1,000 random documents of Latin, Hebrew, Arabic, digits, tabs and emoji, wrapped and not; every stop's x within 0.5, `rectAt` and `positionAt` agree, and each click lands on the reference's place.
  - `"random edits keep it so"`: 500 edits with undo and redo, one line of 300 KB, without wrapping: the longest line grows and shrinks, and the rows at the right edge do not move.
  - `"everything drawn on a row follows it"`: selection, line highlight, search hits, squiggles, folds and their boxes, inline items, carets of a column selection (which counts from the right edge), gutter columns and their clicks, bracket marks, the input-method area.
  - `"a resize and a scroll keep the place"`: the anchored line and the sideways offset.
  - `"switching while editing"`: with a selection, input-method text and the find bar open: text, caret and undo kept.
  - `"the code editor stays"`: in a right-to-left window its draw list is that of a left-to-right one, moved with its box.
  - `"a plain document costs nothing more"`: layout statistics and allocations as before.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Leave a row's own x values alone; only `rowX`, `textBox`, the gutter's box and the sideways reveal know the direction.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'TextEdit|text edit|editor|caret|fold|decoration|find|wrap|gutter|code|mirror' --output-on-failure -j10`, and the new file's cases in build-asan. Expect PASS.
- [ ] **Step 5: Commit** `feat(text): the editor's rows start at the right`.

### Task 8: Lists, grids and trees

**Files:**
- Modify: `src/core/item_view.cpp`, `item_editor.cpp`, `grid_view.cpp`, `tree_view.cpp`, `list_view.cpp`, `item_view_measured.cpp`, their headers' comments
- Test: `tests/core/test_item_view_mirror.cpp` (new), `test_mirror.cpp`

- [ ] **Step 1: Write the failing tests:**
  - ListView: icon, text, end text, check boxes; the editor of a row; reordering with its marker and the dragged row's picture; rows measured from their content.
  - GridView: the first cell at the right; Left goes to the next cell, Right to the one before; Shift, Ctrl and the marquee; a drop between two cells; `visibleRange`, and the fit of columns with room left over.
  - TreeView: indent, guide lines and arrows (closed ones point left); a click on an arrow; Left opens or goes to the first child, Right closes or goes to the parent; drops before, into and after.
  - `"switching during an edit and a drag"`: the edit keeps its text; the drag goes on from where the pointer is.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Place rows and cells by `contentBox()` and reflect inside it.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'item|list|grid|tree|row|model|mirror' --output-on-failure -j10`. Expect PASS.
- [ ] **Step 5: Commit** `feat(items): lists, grids and trees from the right`.

### Task 9: Tables

**Files:**
- Modify: `src/core/table_view.cpp`, `src/core/table_header.cpp`, `include/widgetbox/table_view.hpp`
- Test: `tests/core/test_table_mirror.cpp` (new), `test_mirror.cpp`

- [ ] **Step 1: Write the failing tests:**
  - `"the first column is at the right"`: header and body agree at every sideways offset, also while one is animated and after 300 random scrolls, column changes and resizes; `TableColumn::align` follows the direction.
  - `"resizing a column"`: its handle is at its left edge, a drag to the left widens it, double click fits it, and the column under the pointer stays there when the table is scrolled to its end.
  - `"moving a column"`: drag with the marker and auto-scroll; sort marks; the header's keys.
  - `"cells"`: editing, moving by Tab and arrows, selection, reveals of a column from both sides.
  - `"a saved table"`: widths and order saved in one direction load in the other.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Header and body take their column places from one function.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'table|mirror' --output-on-failure -j10`. Expect PASS.
- [ ] **Step 5: Commit** `feat(table): columns from the right`.

### Task 10: Toolbars and tabs

**Files:**
- Modify: `src/core/toolbar.cpp`, `tab_bar.cpp`, `tab_view.cpp`, their headers' comments
- Test: `tests/core/test_tabs_mirror.cpp` (new), `test_mirror.cpp`

- [ ] **Step 1: Write the failing tests:**
  - Toolbar: order, separators, the overflow button at the left with the items that did not fit, in order, at every width from 40 to 640; arrows and D-pad.
  - TabBar: labels, close buttons, scroll buttons, the "more" list; Left goes to the next tab and the shoulders as they point, in a TabView too; Ctrl+Tab stays "next".
  - `"dragging a tab"`: the gap opens where the pointer is, over tabs of different widths, with auto-scroll, a drop on the same place, a cancel, and a tab torn off; the order after each of 200 random drags is that of the reflected drag left to right.
  - `"switching while a tab is dragged"`: no jump of more than one tab, and a drop where the marker shows.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'tool|tab|mirror' --output-on-failure -j10`. Expect PASS.
- [ ] **Step 5: Commit** `feat(tabs): toolbars and tabs from the right`.

### Task 11: Docking

**Files:**
- Modify: `src/core/dock_space.cpp`, `dock_drag.cpp`, `dock_frame.cpp`, `dock_layout.cpp`, `dock_detail.hpp`, `include/widgetbox/dock.hpp`, `dock_layout.hpp` (comments: Left means "before")
- Test: `tests/core/test_dock_mirror.cpp` (new), `test_mirror.cpp`

- [ ] **Step 1: Write the failing tests:**
  - `"a dock mirrors as a whole"`: random layouts of splits, stacks and hidden panels against the reflected left-to-right one.
  - `"a drop goes where the marker shows"`: each marker and window edge: the panel ends under the marker, and a marker shown at the left stores `DockSide::Right`.
  - `"one file for both"`: saved in each direction the bytes are equal; loaded in the other it is the reflection. Floating frames keep their position, in the window and as system windows.
  - A frame's title bar mirrors; its edges resize where they are, with the cursor of that side.
  - `"switching with a panel under the pointer"`.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** `DockLayout` itself does not know the direction; the dock turns the marker's side into before or after.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'dock|mirror' --output-on-failure -j10`. Expect PASS.
- [ ] **Step 5: Commit** `feat(dock): docking from the right, with the same saved layouts`.

### Task 12: Dates, colours and properties

**Files:**
- Modify: `src/core/calendar.cpp`, `date_field.cpp`, `color_picker.cpp`, `property_grid.cpp`, `property_arrays.cpp`, `property_editors.cpp`, their headers' comments
- Test: `tests/core/test_forms_mirror.cpp` (new), `test_mirror.cpp`

- [ ] **Step 1: Write the failing tests:**
  - Calendar: the week's first day at the right; Left is the next day, Right the one before; the month arrows change sides, point outwards and keep their meaning; ranges.
  - DateField and TimeField: the parts of a date keep their order, the button changes sides; Left and Right move between parts as they point.
  - ColorPicker: columns, labels and swatches mirror; the area and the strips do not, with their clicks and arrow keys; ColorButton.
  - PropertyGrid: names at the right, the divider's drag, nesting, arrays, categories' arrows, Left and Right as in the tree; vectors keep X, Y, Z order from the start.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** The three widgets that call `arrange` on children themselves (Calendar, DateField, Popup) reflect there.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'calendar|date|time|colou?r|property|mirror' --output-on-failure -j10`. Expect PASS.
- [ ] **Step 5: Commit** `feat(widgets): calendars, colour pickers and property grids from the right`.

### Task 13: Dialogs, toasts and screens, and the whole set

**Files:**
- Modify: `src/core/dialog.cpp`, `toast.cpp`, `screen_stack.cpp`, `file_dialog.cpp`, `include/widgetbox/screen_stack.hpp`, `toast.hpp`, `src/code/code_cards.cpp`
- Test: `tests/core/test_overlays_mirror.cpp`, `tests/core/test_direction_switch.cpp` (both new), `test_mirror.cpp`

**Interfaces (produces):** `SlideFrom::Start`, `SlideFrom::End`; the default is `End`.

- [ ] **Step 1: Write the failing tests:**
  - Dialog: title, close button, button order, dragging and resizing by every edge. Toast: each placement, icon, action, close and stacking. ScreenStack: push from the left, pop back, each `SlideFrom`; switching in the middle of a slide ends it at rest. FileDialog: places at the right, paths left to right; its back arrow is at the right and points right, so Alt+Right goes back and Alt+Left forward, as their arrows point.
  - `"every widget again, at other scales"`: all scenarios of the mirror test at 1.25 and 1.5 and at width 641, tolerance one physical pixel.
  - `"every widget, one direction inside the other"`: each scenario right to left inside a left-to-right window, and the reverse.
  - `"switching live"`: each scenario switched after layout has the same draw list as one built in that direction, and switched back as the first; 100 random switches amid random input, in build-asan too.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Empty `kNotYet` and remove it.
- [ ] **Step 4: Run** the full `ctest --test-dir build-gcc -j10`. Expect PASS.
- [ ] **Step 5: Commit** `feat(core): dialogs, toasts and screens from the right`.

### Task 14: Examples, guide and notes

**Files:**
- Modify: `examples/dashboard/`, `examples/editor_shell/main.cpp`, `docs/guides/languages.md`, `layout.md`, `custom-drawing.md`, `README.md`, the gap audit note (gap 34, release notes, native readers), and any example whose own drawn parts need `mirrored()`
- Test: `tests/core/test_languages_guide.cpp`, the examples' smoke tests

- [ ] **Step 1: Write the failing tests:** the guide's code as tests; both examples switched to right to left and back with TestDriver, with their main panels found on the other side and nothing cut off.
- [ ] **Step 2: Implement.** A "Right-to-left layout" switch in the dashboard's Languages card and an entry in editor_shell's View menu, both live, texts in English. The guide's chapter 8 section "What waits for the mirrored layout" becomes a chapter "Right-to-left layout": the call, one part of a window, what mirrors and what does not, margins and offsets, `Start`/`End` against `Left`/`Right`, `Canvas`, arrow icons, media bars, what a custom widget does, and saved layouts.
- [ ] **Step 3: Release notes:** the new enum values, `SlideFrom::End` as default, `fillFrom()`.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'guide|dashboard|editor_shell|docs' --output-on-failure -j10`. Expect PASS.
- [ ] **Step 5: Commit** `docs(layout): a chapter on right-to-left layout, and a switch in two examples`.

## After the last task (controller)

Final whole-branch review and its fix wave, then: gcc with the full suite, ASan+UBSan (with the display set), the whole clang build, the MSVC conversion scans, the gcc-15, gcc-16, Wine, docs, nocode and TSan jobs, the old-HarfBuzz build, an Apple-like clang + libc++ build and its tests, and the Android job. Compare `widgetbox_hud_bench` and the library's size with main's. Look at pictures of every widget in both directions, and of both examples; show the examples to the user. Then ask before merging or pushing.
