# Gap batch 10: testing and accessibility — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** close gaps 14 and 30 and add the screen reader Edit action, then move the examples onto them.

**Architecture:** the label link lives in the lazily allocated `detail::AccessOverrides` and is applied in `Widget::describeAccessibilityInto`; bridges get the label's node id and look it up in their own tree or snapshot. Edit is one more `AccessAction`, routed as SetText is in the views and as Refresh is in the bridges. `TestDriver` is a class in core over the public event queue; it finds things in the accessibility tree through the internal `AccessTreeBuilder`.

**Tech Stack:** C++26, doctest, CMake/Ninja, the existing WidgetBox core and native module, Java for Android.

**Spec:** `docs/superpowers/specs/2026-12-26-gaps-b10-testing-a11y-design.md`

## Global Constraints

- **Additive.** Existing tests pass unchanged, except tests that list every `AccessAction`, and tests of a NumberField with a DragLabel and no name (the spec's Compatibility). Each such edit is named in the task's report.
- **Exact names from the spec:** `widgetbox/test_driver.hpp`, `TestDriver`, `TestDriverError`, `find`, `findByTag`, `exists`, `click`, `doubleClick`, `rightClick`, `hover`, `drag`, `wheel`, `press`, `moveTo`, `release`, `tap`, `longPress`, `swipe`, `pinch`, `key`, `shortcut`, `type`, `pad`, `padAxis`, `connectPad`, `wait`, `waitUntil`, `setFrame`, `tree`; `setLabeledBy`, `labeledBy`, `AccessInfo::labeledBy`; `AccessAction::Edit`, shown as "Edit" and on AT-SPI "edit".
- **New enum values and struct fields go at the end.**
- **`widgetbox.hpp` does not include `test_driver.hpp`.**
- **No cost when unused:** no allocation for a widget without a link; describing an unchanged tree still allocates nothing.
- **No real system access.** No test reaches the session bus, the real accessibility bus, the real display or an audio device. AT-SPI tests use the existing private test bus.
- **Android and devices:** implementers never run adb, an emulator or the Android job. The controller runs `cmake -DJOB=android -P tools/ci/run.cmake` at the end.
- **CI traps:**
  - no int-to-float conversion without a cast; no `std::map::at` with string_view; no range-for over a member of a temporary; `if constexpr` for constant conditions;
  - no `std::min`/`std::max` mixing `size_t` with `std::uint64_t`: give the template argument (Apple);
  - in a class template, `x.template add<T>()` on a dependent object (Apple clang);
  - no ';' in a doctest test name; no `[[gnu::...]]` attributes; no new virtual overload of an existing virtual name;
  - a test that presses Ctrl shortcuts calls `ctx.setAppleModifiers(false)`; tests of Cmd call it with true;
  - zero-allocation checks warm up first, then count (MSVC grows vectors 1.5x).
- **Apple and Windows code is compiled only in CI:** keep `access_mac.mm`, `access_ios.mm` and `access_win32.cpp` edits close to the lines beside them. The controller runs the Wine job at the end.
- **Documentation.** Each public addition gets a doc comment; `widgetbox_docs_check` stays clean; internal friends in public headers sit inside `/// @cond WB_INTERNAL` … `/// @endcond`. The release-notes list in `docs/superpowers/notes/2026-12-20-v1-gap-audit.md` gets the spec's Compatibility items.
- **Commands.** Build with `cmake --build build-gcc -j10` and check its output before testing (a failed build leaves stale binaries that pass). Test with `ctest --test-dir build-gcc -R '<pattern>' --output-on-failure`. Test files in `tests/core/` are globbed. New library sources go into the root `CMakeLists.txt` list in alphabetical place.
- **Examples** carry no helper for anything this batch adds.

## Review Focus

1. **A target destroyed by the call that uses it, or between `find` and its use** (a click that closes its dialog, a handler that destroys the window): no use after free; the next use throws "is gone". Tests in Tasks 4 and 5.
2. **A label and its control with the same name**: `find("Volume")` gives the slider, not an error, though its Label is called Volume too. Test in Task 5.
3. **Something still moving when it is clicked** (a dialog sliding in, a smooth scroll to the target): the click lands on it, or fails with a reason; it never lands on what was there before. Tests in Task 4.
4. **A label whose text changes while it is hidden, or that lives in another window**: the control's name is right at the next description, and no bridge gets a relation to a node it does not have. Tests in Tasks 1 and 3.
5. **Two clicks in a row at the same place**: two single clicks, never a double click, though no time passes between them. Test in Task 4.

---

### Task 1: The label link

**Files:**
- Modify: `include/widgetbox/widget.hpp` (after `setAccessibleRole`, :597), `include/widgetbox/accessibility.hpp` (`AccessNodeId` moves above `AccessInfo`; `AccessInfo`; `detail::AccessOverrides`), `src/core/accessibility.cpp` (:114-205), `src/core/access_tree.cpp` (`nameInto` :174, `resetInfo` :206, `sameButValue` :39), `src/core/number_field.cpp` (`DragLabel::setTarget`, :537), `include/widgetbox/number_field.hpp` (:332-339)
- Test: `tests/core/test_labeled_by.cpp` (new), `tests/alloc/test_alloc_access.cpp`

**Interfaces:**
- Produces: `void Widget::setLabeledBy(Widget* label)`; `Widget* Widget::labeledBy() const`; `std::optional<AccessNodeId> AccessInfo::labeledBy` (last field: the label widget's id, part 0, set even when the label is in no tree).

- [ ] **Step 1: Write the failing tests:**
  - `"labeled by names the control after its label"`: a Slider linked to `Label("Volume")` describes name "Volume" and `labeledBy == AccessNodeId{label.serial(), 0}`. After `label.setText("Loudness")` and an update, the active tree's node says "Loudness" and the recording bridge got a NodeChanged for the slider.
  - `"labeled by order"`: `setAccessibleName("X")` wins over the link; clearing it returns "Volume"; the link wins over a Checkbox's own text; a label with an empty name leaves the control its own name.
  - `"labeled by uses the label's accessible name"`: the label's `setAccessibleName` is what the control gets.
  - `"labeled by is one step"`: a and b linked to each other describe without recursing, each with the other's own name; a widget linked to itself is a no-op (`labeledBy()` is null).
  - `"labeled by is cleared with the label"`: destroying the label gives `labeledBy() == nullptr` and the old name; destroying the control first, then the label, is safe; null clears.
  - `"labeled by a hidden label"`: with the label `setVisible(false)`, or `setAccessibilityHidden(true)`, the control is still named after it, and a changed text of the hidden label reaches the tree at the next flush.
  - `"labeled by survives moving"`: reparenting either widget keeps the link.
  - `"drag label names its field"`: `DragLabel("Value", &number)` names number "Value"; `setTarget(&other)` clears its own link on the old field and sets the new one; an app's `number.setLabeledBy(&title)` set before or after `setTarget` stays.
  - alloc: `"a flush with linked labels and no change allocates nothing"`.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** The link and the ScopedConnection to the label's `destroyed` go in `AccessOverrides`. `nameInto` keeps its order with the link second (accessible name, link, `label()`, description); the label's own name is taken by a variant that skips the label's link. A label change calls `notifyAccessibilityChanged` on the control when no repaint would carry it (the hidden case).
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'labeled by|drag label|access|alloc' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Commit** `feat(a11y): setLabeledBy names a control after its label`.

### Task 2: The Edit action

**Files:**
- Modify: `include/widgetbox/accessibility.hpp` (enum :41 and its comment), `src/core/item_view.cpp` (`describeEditable` :2450, `performAccessibilityRowAction`, `performAccessibilityCellAction`), `src/core/table_view.cpp` (:484), `src/native/access_map.hpp` (:43, :72), `src/native/access_map.cpp` (:72, :98, :245), `src/native/access_map_desktop.cpp` (:263), `src/native/access_mac.mm` (:1055), `src/native/access_ios.mm` (comments :24, :266), `platform/android/app/src/main/java/org/widgetbox/app/WidgetBoxAccessibility.java` (:204)
- Test: `tests/core/test_item_edit.cpp`, `tests/native/test_access_map.cpp` (:691), `tests/native/test_access_map_desktop.cpp` (:500), `tests/native/test_access_mac.mm`

**Interfaces:**
- Produces: `AccessAction::Edit` after `Refresh`; `android_action::kEdit = 0x20000000`.

- [ ] **Step 1: Write the failing tests:**
  - `"Edit is offered where SetText is"`: in ListView, TreeView, GridView and a TableView cell, on when `setEditable(true)` and `canEdit`; off when either is false or the view is disabled. A row whose edit text differs from its shown text offers it too.
  - `"Edit opens the editor"`: the action, then an update, leaves the editor open on that row (and column) with focus, `editStarted` once, and the tree's focus on the editor's node.
  - `"Edit is refused for a row that changed"`: requested with an old `partsChange` after an insert above, returns false. Requested, then the row removed before the update: nothing opens. Requested, then a row inserted above: the asked row opens.
  - `"Edit leaves Activate alone"`: Activate still emits `activated`; a TextField, ComboBox and NumberField do not offer Edit.
  - native: android bit both ways and not mixed with Refresh's; iOS custom action "Edit" after "Refresh"; AT-SPI "edit" after "refresh". macOS: a node with both gives two custom actions, "Refresh" then "Edit".
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** The action calls `beginEdit(key, column)` and refuses as Activate does (`keysBehind()`). macOS builds its custom actions from a list of both. The Java side adds `ACTION_EDIT = 0x20000000` with the label "Edit" beside REFRESH.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'Edit|edit|Refresh|access' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Commit** `feat(a11y): an Edit action opens the in-place editor`.

### Task 3: The label relation in the bridges

**Files:**
- Modify: `src/native/access_snapshot.hpp` (:38, :115, :147), `src/native/access_snapshot.cpp`, `src/native/access_atspi.cpp` (:800), `src/native/access_win32.cpp` (:629), `src/native/access_mac.mm` (after `accessibilityParent`, :861), `WidgetBoxAccessibility.java` (:50, `createAccessibilityNodeInfo`)
- Test: `tests/native/test_access_snapshot.cpp`, `test_access_atspi.cpp`, `test_access_win32.cpp`, `test_access_mac.mm`

**Interfaces:**
- Consumes: `AccessInfo::labeledBy` (Task 1).
- Produces: `int AccessSnapshotNode::labeledBy = -1` (the label's virtual id in the same snapshot, -1 when none); `android_node::kLabeledBy = 15`, `kSize = 16`; Java `N_LABELED_BY = 15`, `N_SIZE = 16`.

- [ ] **Step 1: Write the failing tests:**
  - `"snapshot resolves the label"`: the id of the label's node; -1 for a label that is accessibility-hidden or in another window; packed and unpacked for Android.
  - `"AT-SPI relation set"`: on the private bus, GetRelationSet of the slider is one relation of type 2 (LABELLED_BY) with the label's path; empty for a node without one.
  - UIA: `UIA_LabeledByPropertyId` gives a provider whose name is the label's; empty without one. macOS: `accessibilityTitleUIElement` is the label's element; nil without one.
- [ ] **Step 2: Run to see them fail** (UIA and macOS tests are compiled by their own jobs).
- [ ] **Step 3: Implement.** Resolve in `buildSnapshot` once every node has its virtual id, since a label may follow its control. Java: `info.setLabeledBy(mHost, id)` when it is not -1. iOS needs nothing.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'snapshot|AT-SPI|atspi|access' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Docs and commit.** `docs/guides/accessibility.md`: the label link, the Edit action, what each platform gets. Commit `feat(a11y): the label relation on AT-SPI, UIA, macOS and Android`.

### Task 4: TestDriver: mouse, keyboard and time

**Files:**
- Create: `include/widgetbox/test_driver.hpp`, `src/core/test_driver.cpp`, `tests/core/test_test_driver.cpp`
- Modify: root `CMakeLists.txt` (:30), `docs/api.dox` (a "Testing" group)

**Interfaces:**
- Produces, in `namespace wb`:

```cpp
class TestDriverError : public std::runtime_error { using std::runtime_error::runtime_error; };

class TestTarget {               // implicit from each; does not keep a widget alive
public:
    TestTarget(Widget& w);
    TestTarget(Vec2 point);      // window layout units, used as it is
    TestTarget(Rect area);       // its centre, used as it is (a row's itemRect, a tab's tabRect)
    Widget* widget() const;      // the widget, or the one a found part belongs to; null for a point or once gone
};
struct TestClick { int button = 0; Modifiers mods{}; int count = 1; };
struct TestDrag  { int button = 0; Modifiers mods{}; int steps = 8; };

class TestDriver {
public:
    explicit TestDriver(Window& window);
    void click(const TestTarget& at, TestClick how = {});
    void doubleClick(const TestTarget& at, Modifiers mods = {});
    void rightClick(const TestTarget& at, Modifiers mods = {});
    void hover(const TestTarget& at);
    void press(const TestTarget& at, TestClick how = {});
    void moveTo(const TestTarget& at);
    void release();
    void drag(const TestTarget& from, const TestTarget& to, TestDrag how = {});
    void wheel(const TestTarget& at, Vec2 notches);
    void key(Key k, Modifiers mods = {});
    void shortcut(std::string_view text);
    void type(std::string_view text);
    void send(Event e);          // any other event, as a platform queues it, then a frame
    void wait(double seconds);
    void waitUntil(const std::function<bool()>& condition, double timeoutSeconds = 5);
    void setFrame(std::function<void(double)> frame);
    std::string tree() const;
};
```

- [ ] **Step 1: Write the failing tests.** Real widgets in a 400 x 300 window; each pointer test at `setUserScale` 1, 1.5 and 0.75 where it says "zoomed":
  - `"test driver clicks a button"` (zoomed; also under a rotated and scaled render transform, and in a popup): `clicked` once, the pointer left over the button, focus as a user's click gives.
  - `"test driver click count and buttons"`: two `click`s in a row at the same place give a TextField no word selection; `doubleClick` selects the word; `rightClick` opens a context menu; `mods.primary` arrives as Ctrl, and with `setAppleModifiers(true)` as Super.
  - `"test driver scrolls to its target"`: a button 1000 units down a ScrollArea, with smooth scrolling off and on, is shown and clicked.
  - `"test driver waits for a moving target"`: a button in a dialog with an entrance animation is clicked where it ends up.
  - `"test driver drags"`: a Slider's thumb to its middle; an item reordered in a list; `press`, `moveTo`, `release` shows the drag held between; both ends below the fold of one ScrollArea; two ends that cannot both show throw.
  - `"test driver wheel and hover"`: one notch scrolls as `ScrollEvent` does; a tooltip shows after `hover` and `wait(1)`.
  - `"test driver types"`: "aé😀" arrives as one event for each character; '\n' presses Enter and '\t' presses Tab; with `setMaxLength(2)` the field keeps two.
  - `"test driver shortcuts"`: "Primary+S" triggers a Command with both kinds of modifiers; "Nope+S" throws naming the text.
  - `"test driver time"`: `wait(0.5)` runs 30 frames and adds 0.5 s to `Context::time()`; `waitUntil` returns at the first frame that holds, or throws "the condition did not hold within 5 s"; `setFrame`'s function gets every frame and must update the context itself; a negative or non-finite time throws.
  - `"test driver says what is wrong"`: each throws `TestDriverError` with the widget's name in the text: hidden ("Save is hidden"), hidden by an ancestor (names it), disabled, no size, clipped with nothing that can scroll, covered (names the widget on top), behind a modal, not in this window, `type` with nothing focused, `release` with nothing pressed, `press` while pressed.
  - `"test driver survives destruction"`: a click whose handler destroys the button, its dialog, or the window; the next call on each throws "is gone"; so does a TestTarget made before.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Rules the tests do not settle:
  - A widget target is held by its serial and looked up at each use.
  - A mouse press is Move, Down with an explicit click count, Up, each followed by one frame of 0 s. Only `wait`, a settling target and the touch gestures pass time.
  - To act on a widget: check it is shown and enabled, `scrollIntoView()`, run 1/60 s frames until its drawn rect is the same twice (at most 2 s, then throw), take the centre of its visible part, and check `Window::widgetAt` there is the target, a descendant, or, for a target that is not hit-test visible, its nearest ancestor that is.
  - `drag` reveals `to`, then `from`, and checks both are still visible before pressing. `to` may be disabled.
  - The constructor throws for a preview window and a world screen's window: their input does not come from the queue.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'test driver|umbrella' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Commit** `feat(testing): TestDriver works a window with the mouse and keyboard`.

### Task 5: TestDriver: finding by name and tag

**Files:**
- Modify: `include/widgetbox/test_driver.hpp`, `src/core/test_driver.cpp`, `src/core/access_tree_builder.hpp` if a lookup is missing
- Test: `tests/core/test_test_driver_find.cpp` (new)

**Interfaces:**
- Consumes: `TestTarget`, `TestDriver` (Task 4); link names (Task 1).
- Produces: `TestTarget find(std::string_view name) const`; `TestTarget find(std::string_view name, AccessRole role) const`; `Widget& findByTag(std::string_view tag) const`; `bool exists(std::string_view name) const`; `bool exists(std::string_view name, AccessRole role) const`.

- [ ] **Step 1: Write the failing tests:**
  - `"test driver finds by name"`: a Button by its text, a Slider by its label, a menu item in an open menu, a tab, a list row, a table cell; each is then clicked and does its job. The same with a screen reader active and with none, and nothing left active after.
  - `"test driver prefers the control"`: a Label "Volume" and the Slider it names: `find("Volume")` is the slider; `find("Volume", AccessRole::Text)` is the label. A Button and the Label inside it: the button.
  - `"test driver find failures"`: no match lists the names there are; two buttons "Delete" list both with their roles and places; an empty name throws.
  - `"test driver finds what a reader can"`: hidden widgets, those behind a modal and accessibility-hidden ones are not found.
  - `"a found row follows its data"`: found, then rows inserted above: the click lands on the same row. Removed: "is gone". Scrolled out of view: throws and says to scroll the view to it first.
  - `"test driver finds by tag"`: one match is returned; none or two throw; `exists` never throws for a missing name.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Use the active tree when it is fresh, else describe once into a scratch tree as `Context::dumpAccessibilityTree` does. Names match exactly. When several match, those with role Text, Generic, Group, Image or Tooltip step back if exactly one other is left. A part keeps its `detail::AccessPartTarget`, so it follows its row.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'test driver|found row' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Commit** `feat(testing): TestDriver finds things by the name a screen reader uses`.

### Task 6: TestDriver: touch and gamepad

**Files:**
- Modify: `include/widgetbox/test_driver.hpp`, `src/core/test_driver.cpp`
- Test: `tests/core/test_test_driver_touch.cpp` (new)

**Interfaces:**
- Produces: `void tap(const TestTarget& at)`; `void longPress(const TestTarget& at)`; `void swipe(const TestTarget& from, const TestTarget& to, double seconds = 0.2)`; `void pinch(const TestTarget& at, float scale, double seconds = 0.3)`; `void connectPad(GamepadType type, int id = 0)`; `void pad(GamepadButton b, int id = 0)`; `void padAxis(GamepadAxis a, float value, int id = 0)`.

- [ ] **Step 1: Write the failing tests:**
  - `"test driver taps"`: a Button's `clicked` once with a Touch pointer; two taps in a row are not a double tap.
  - `"test driver long press"`: opens a context menu, with `longPressSeconds` 0.5 and 1.2; time moves by that long.
  - `"test driver swipes"`: scrolls a list by the distance less the touch slop, and a quick one goes on after the finger lifts; a swipe recogniser reports the direction.
  - `"test driver pinches"`: a pinch recogniser's total scale is 2 for `pinch(w, 2)` and 0.5 for `pinch(w, 0.5)`, within 0.05; a scale of 0 or NaN throws.
  - `"test driver gamepad"`: A activates the focused button; D-pad down moves focus; `connectPad(PlayStation)` then a button makes the input family PlayStation; `padAxis` moves focus once past its threshold and `padAxis(…, 0)` rests it.
  - `"touch input is released after a throw"`: a swipe to a missing target leaves no finger down.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Gestures run 1/60 s frames. Taps are kept apart by lifting the finger and passing `doubleTapSeconds` before a second tap at the same place. The pinch's fingers start 50 units each side of the centre, less when the window is smaller, and stay inside it.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'test driver|touch input' --output-on-failure`. Expect PASS.
- [ ] **Step 5: Commit** `feat(testing): TestDriver touch gestures and gamepad`.

### Task 7: Desktop examples on TestDriver

**Files:**
- Modify: `examples/data_views/main.cpp` (:635-975), `examples/editor_shell/main.cpp` (:1192-1655), `examples/scene_editor/core/tour.cpp` (:27-68), `tests/examples/scene_editor/test_editor.cpp` (:124-147), `tests/examples/scene_editor/test_scene_view.cpp` where it has the same helpers

**Interfaces:** consumes Tasks 4 to 6. A row is `view.itemRect(i)`, passed as a Rect.

- [ ] **Step 1:** Record what each run checks today: `ctest --test-dir build-gcc -R 'data_views|editor_shell|scene_editor' --output-on-failure`, and count the `check(` calls in each file.
- [ ] **Step 2:** Replace pointer, click, drag, key, type, wheel, centre and primary-modifier helpers with one `TestDriver` each. OS drops use `send`. Checks and their messages stay; a `TestDriverError` is printed and makes the run fail.
- [ ] **Step 3:** Run Step 1's command: PASS, with no fewer checks. `grep -n queueEvent` finds nothing in these files.
- [ ] **Step 4: Commit** `refactor(examples): the desktop examples drive themselves with TestDriver`.

### Task 8: Game and media examples on TestDriver

**Files:**
- Modify: `examples/inventory/smoke.cpp`, `examples/inventory/screen.hpp`, `examples/media_player/smoke.cpp`, `examples/media_player/player.hpp`, `examples/game_menu/main.cpp` (:287-372), `examples/dashboard/main.cpp` (:817), `examples/hud_demo/main.cpp` (:518), `examples/skin_gallery/main.cpp` (:397), `tests/examples/game_ui/game_fixture.hpp`, `tests/examples/game_ui/test_flow.cpp` (:60-100)

- [ ] **Step 1:** As Task 7 Step 1 for `'inventory|media_player|game_menu|game_ui|dashboard|hud_demo|skin_gallery'`.
- [ ] **Step 2:** Replace the drivers as in Task 7; the game fixture gives its own step to `setFrame`. `game_ui`'s tour (`host/tour.*`) keeps its step list: it runs inside the app's event loop. Where a run needs a key or button held across frames, use `send`. A single event queued inside a live app loop (hud_demo, dashboard) stays if the driver, which runs its own frames, does not fit; say which in the report.
- [ ] **Step 3:** Run Step 1's command: PASS, with no fewer checks.
- [ ] **Step 4: Commit** `refactor(examples): the game and media examples drive themselves with TestDriver`.

### Task 9: Label links in the examples, the guide and the release notes

**Files:**
- Modify: `examples/theme_switcher/main.cpp` (:85-115), `examples/game_ui/core/screens/settings_screen.cpp` (:30-60, :80, :126), `examples/editor_shell/main.cpp` (:368, :399, only if a visible label widget is at hand), README.md (the accessibility section and the guide list, :624), `docs/superpowers/notes/2026-12-20-v1-gap-audit.md` (gaps 14, 30, the batch 10 entry, release notes)
- Create: `docs/guides/testing.md`, `tests/core/test_testing_guide.cpp`

- [ ] **Step 1:** `setLabeledBy` replaces `setAccessibleName` wherever a visible label beside the control has that text; theme_switcher's number field needs neither, its DragLabel does it. Names without a visible label stay.
- [ ] **Step 2:** Run `ctest --test-dir build-gcc -R 'theme_switcher|game_ui|editor_shell' --output-on-failure`: PASS, with the same accessible names in game_ui's accessibility test.
- [ ] **Step 3:** Write `docs/guides/testing.md` ("Testing your UI"): linking core, a complete doctest test of a small sign-in form (type a name, click "Sign in", check the result), finding by name, time, touch and pad, reading a failure, `setFrame` for games, and what the driver does not do. `test_testing_guide.cpp` holds the same test, so the guide's code is known to compile and pass.
- [ ] **Step 4:** Mark gaps 14 and 30 and the Edit entry done in the audit note; add the release notes. Run `ctest --test-dir build-gcc -R 'docs|guide' --output-on-failure`: PASS.
- [ ] **Step 5: Commit** `docs+examples: label links, the testing guide and batch 10's release notes`.
