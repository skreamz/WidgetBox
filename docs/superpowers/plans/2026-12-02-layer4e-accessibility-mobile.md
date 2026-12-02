# Layer 4e: Accessibility Core plus the Android and iOS Bridges — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:**
- Every built-in widget exposes a role, a name, a value, its states and its actions. Spec §2 goal 7 and §6 cover:
  - "One accessibility tree, built lazily";
  - "Virtualised views";
  - "Games and screen readers";
  - "Testing accessibility".
- Custom widgets set the same properties through one small API.
- The tree exists only while a screen reader is active, and costs nothing otherwise.
- TalkBack (Android) and VoiceOver (iOS) can navigate, read, activate, adjust, scroll and edit.

**Architecture:**
- **The core (no OS calls).** It owns the data model (`accessibility.hpp`), the per-widget description virtuals, and an `AccessTree`.
  - The `Context` builds the tree only while a bridge is installed and reports an active reader.
  - The tree is re-described for windows that will redraw, diffed, and flushed to the bridge as one batch of events at the end of `update()`, inside a `DispatchGuard`.
- **Actions from the reader** are queued and run in the next `update()` through each widget's own user path, so they behave exactly as the same action done by hand.
- **The native module** turns the core events into platform calls:
  - **Android** uses an `AccessibilityNodeProvider` on a `WidgetBoxSurface` that subclasses SDL's `SDLSurface`, reading an immutable snapshot that the host thread publishes.
  - **iOS** uses `UIAccessibilityElement`s on SDL's view, read directly on the main thread, which is the host thread there.

**Tech Stack:**
- C++26 core.
- JNI with Java (`android.view.accessibility`, API 24+).
- Objective-C++ with UIKit `UIAccessibility`.
- doctest.
- The existing smoke scripts, using `uiautomator dump` on Android.

**Spec:** `docs/superpowers/specs/2026-11-29-layer4-mobile-polish-design.md` (Layer 4e: §2 goal 7, §4, §6, §8). The Layer 1–3 guarantees and the 4a–4d rulings still bind.

**Depends on:** 4d (main at c7cf237): the `native::Platform` sources, the `Shared`/`Source` pattern, `WidgetBoxActivity` re-creation, and `afterSdlCallback`.

## Global Constraints

- **Language and libraries:**
  - C++26, the subset all target compilers support.
  - The iOS 15 and NDK bans: no `std::filesystem`, `std::format`, `std::regex`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `std::expected` or `std::span::at`. Also no `std::atomic<std::shared_ptr>`, and no C++23 library feature missing from the NDK's or Apple's libc++.
  - MIT; ASCII-only public headers; `-Werror`. Every new target calls `wb_set_warnings`.
  - doctest test names contain no `;`. No enumerator is named `None` (X11).
  - Public headers of `widgetbox::native` include no OS header.
- **The core takes no OS calls** (spec §5). `accessibility.hpp` and `AccessTree` are pure data and logic.
- **No new heavy dependency.**
  - Android uses only the platform SDK and SDL's Java. iOS uses UIKit.
  - **SDL's sources are never patched.** `WidgetBoxSurface` subclasses SDL's `SDLSurface` through SDL's own `protected SDLSurface createSDLSurface(Context)` hook.
- **Timing:**
  - Bounds are counted, never wall-clock, in tests.
  - Nothing polls.
  - A still window with nothing focused has `needsRedraw() == false` and `timeUntilNextTimer() == nullopt`, whether or not a bridge is installed and active.
- **Traps CI has already caught:**
  - No range-for over a member or `.at()` of a temporary (clang-20 `-Wdangling-gsl`).
  - No `int += bool` (MSVC). No `%zu` in `SDL_Log` (MinGW).
  - Zero-allocation tests warm up by running the whole measured script once (MSVC vectors grow 1.5x).
  - GCC `-Wshadow` ≈ MSVC C4458 ≈ clang-20 `-Wshadow-uncaptured-local`: never name a local, including a lambda local inside a static member, after a member of any enclosing class.
  - No implicit narrowing.
  - No SDL symbol newer than 3.4.2 without `SDL_VERSION_ATLEAST(3, 4, 3)`.
  - Objective-C++ builds with `-fobjc-arc` and `OBJCXX_STANDARD 26`.
- **Android:**
  - Android testing runs only through `cmake -DJOB=android -P tools/ci/run.cmake` (`-DEXTENDED=ON` for extended steps), on the isolated `widgetbox-test` emulator on port 5580.
  - Never run a bare adb. Never touch emulator-5554, emulator-5556 or device 3B15AB00E3K00000. Never move, rename or delete an AVD.
  - Settings change only through `adbx`, and are restored in the step and in the EXIT `trap`. Smoke holds are one device shell with a 2 s hold.
  - The Java UI thread never touches the `Context`. It reads a snapshot and posts actions.
- **CI cost** (spec §6):
  - **On every push**, in the existing jobs:
    - the core, alloc, sdl3 and native tests;
    - the example tree walk;
    - the Android `uiautomator` accessibility step in the plain smoke run.
  - **Only on dispatch with `extended=true`:**
    - the iOS accessibility marker step;
    - the Android "accessibility after re-creation" step.
  - No nightly schedule (4g decides it).
- **Local test jobs:**
  - `cmake -DJOB=<default|tsan|libcxx|lavapipe|nocode|android> -P tools/ci/run.cmake`.
  - Iterate in `build-ci-default` with `widgetbox_core_tests`, `widgetbox_alloc_tests`, `widgetbox_sdl3_tests` and `widgetbox_native_tests`, each run as `-sf="*<file>.cpp"`.
  - Never push or trigger a workflow from a task.
  - Windows, macOS and iOS are verified by CI only. Keep `.mm` files thin; their logic lives in pure functions tested on Linux.
- **Verification:**
  - Confirm that `cmake --build` exited 0 before trusting ctest. Use `--no-tests=error`.
  - Check `grep -c "runtime error"` (UBSan) and `grep -c "WARNING: ThreadSanitizer"` (TSan).
  - Report anything not run as **not run**.
- **Existing behaviour is the default.** Every existing test passes unchanged:
  - `wb::Role` and every widget's `role()` are unchanged. The accessibility role is the separate `AccessRole`, because `Dialog`'s Enter handling and about 54 tests read `Role`.
  - With no bridge, or a bridge reporting no active reader, there is no tree, no allocation and no per-frame work. Task 2 pins this.
  - An accessibility action emits exactly the signals the same action does by hand.
- **Lifetime:**
  - Every accessibility action runs inside a `Context::DispatchGuard` in `update()`. A node whose widget is gone, or is pending removal, is a no-op.
  - The bridge is detached (`ctx.setAccessibilityBridge(nullptr)`) before the native `Platform` is destroyed. This uses the same pattern as haptics.
  - The bridge's event callback must not change the widget tree. The tree it is handed is valid only during the call.

## Review Focus

1. **A widget destroyed while the reader holds its node, or between an action's request and its run.**
   - Expected: the action is a no-op, a `TreeChanged` event removes the node, and nothing crashes.
   - Tests: Task 2, "an action on a widget destroyed before the update is a no-op" and "an action whose handler destroys its widget is safe".
2. **A modal dialog is open.**
   - Expected: the reader cannot reach anything outside the modal region, and can again after the dialog closes. A `ScreenChanged` event fires both times.
   - Tests: Task 2, "nodes outside the modal region are not in the tree"; Task 4 (Dialog).
3. **A password field.**
   - Expected: its text is never exposed. The value is empty, `states.password` is set, and the field's length is not given.
   - Tests: Task 3, "a password field exposes no text".
4. **A HUD value changes once and the app goes idle.**
   - Expected: the throttled final `ValueChanged` still arrives at most 0.5 s later, through a one-shot timer. When nothing changes, no event and no frame happen.
   - Tests: Task 2, "a throttled value change is delivered after the window though the app is idle" and "an idle window flushes nothing".
5. **The reader is turned on or off mid-session, and Android re-creates the activity.**
   - Expected:
     - the tree is built when the reader turns on;
     - the tree is freed when it turns off;
     - the Android provider answers again after re-creation.
   - Tests: Task 2, "turning the reader off frees the tree"; Task 9, the extended "accessibility after re-creation" step.

---

### Task 1: The accessibility model and the widget API

**Files:**
- Create:
  - `include/widgetbox/accessibility.hpp`
  - `src/core/accessibility.cpp`
  - `tests/core/test_access_model.cpp`
- Modify:
  - `include/widgetbox/widget.hpp` (members, virtuals and friends)
  - `src/core/widget.cpp`
  - `src/core/CMakeLists.txt`
  - `include/widgetbox/widgetbox.hpp` (include the new header)

**Interfaces (Produces; `namespace wb`):**
```cpp
enum class AccessRole : std::uint8_t {
    Generic, Group, Text, Button, Checkbox, Radio, Slider, SpinButton, ProgressBar, TextField,
    TextArea, ComboBox, List, ListItem, Tree, TreeItem, Table, Row, Cell, ColumnHeader, Grid,
    TabList, Tab, TabPanel, Menu, MenuBar, MenuItem, Toolbar, Separator, Image, Dialog, Alert,
    Status, ScrollArea, Splitter, Window, Tooltip
};
enum class AccessAction : std::uint8_t {
    Activate, Increment, Decrement, ScrollForward, ScrollBackward, Expand, Collapse, SetText,
    SetSelection, Focus, ShowMenu, Dismiss
};
enum class AccessLive : std::uint8_t { Off, Polite, Assertive };
struct AccessStates {
    bool disabled = false, focusable = false, focused = false, checkable = false, checked = false,
         mixed = false, selectable = false, selected = false, expandable = false, expanded = false,
         readOnly = false, modal = false, password = false, multiline = false;
    bool operator==(const AccessStates&) const = default;
};
struct AccessActions {
    std::uint16_t bits = 0;
    void add(AccessAction a);
    bool has(AccessAction a) const;
    bool operator==(const AccessActions&) const = default;
};
struct AccessRange {
    double min = 0, max = 0, now = 0, step = 0;
    bool operator==(const AccessRange&) const = default;
};
struct AccessArgs { std::string text; int selectionStart = 0, selectionEnd = 0; };
// value: the spoken value text. Selection offsets are UTF-8 byte offsets into value; bridges
// convert. Collection fields are -1 when unknown or not applicable.
struct AccessInfo {
    AccessRole role = AccessRole::Generic;
    std::string name, description, value;
    std::optional<AccessRange> range;
    AccessStates states;
    AccessActions actions;
    AccessLive live = AccessLive::Off;
    int selectionStart = -1, selectionEnd = -1;
    int rowCount = -1, columnCount = -1, rowIndex = -1, columnIndex = -1, level = -1;
    bool operator==(const AccessInfo&) const = default;
};
// part 0 is the widget itself; part i + 1 is the widget's accessibility part i.
struct AccessNodeId {
    std::uint64_t widget = 0;
    std::uint32_t part = 0;
    auto operator<=>(const AccessNodeId&) const = default;
};
AccessRole defaultAccessRole(Role r);   // the mapping table below; Role values without a row -> Generic
std::string_view accessRoleName(AccessRole r);  // "Button", ... (for dumps and tests)
```
- Widget (public):
  - `void setAccessibleName(std::string)`
  - `void setAccessibleDescription(std::string)`
  - `void setAccessibleRole(std::optional<AccessRole>)`
  - `void setAccessibilityHidden(bool)` and `bool accessibilityHidden() const` (hides the whole subtree)
  - `void notifyAccessibilityChanged()` (forces a re-describe at the next flush even when nothing repaints)
  - `void describeAccessibilityInto(AccessInfo& out) const`: non-virtual. It resets `out`, calls the virtual `describeAccessibility`, then applies the overrides (name, description, role) last.

  The overrides are stored in a lazily created `std::unique_ptr<detail::AccessOverrides>`, so a widget that never sets one allocates nothing.
- Widget (protected virtuals, for custom widgets):
  - `virtual void describeAccessibility(AccessInfo&) const;` The default:
    - role `defaultAccessRole(role())`, name `label()`, description `tooltip()`;
    - `states.disabled = !enabled()`, `focusable = focusable()`, `focused = hasFocus()`, `checked = state() & Checked`;
    - actions: Activate when `focusable()`; Focus when `focusable()`; ShowMenu when `contextMenu()`.
  - `virtual bool performAccessibilityAction(AccessAction, const AccessArgs&);` The default:
    - Activate calls `activate()` when enabled;
    - Focus calls `focus()`;
    - ShowMenu calls `showContextMenuAt` at the centre;
    - anything else returns false.
  - `virtual int accessibilityPartCount() const { return 0; }`
  - `virtual void describeAccessibilityPart(int index, AccessInfo&) const {}`
  - `virtual Rect accessibilityPartRect(int index) const { return {}; }` (in the widget's own frame)
  - `virtual bool performAccessibilityPartAction(int index, AccessAction, const AccessArgs&) { return false; }`
  - `virtual bool accessibilityHidesChildren() const { return false; }` (a view whose parts replace its child widgets)
- `friend class detail::AccessTreeBuilder;` is added to Widget's friends.

`defaultAccessRole` table:

| Role | AccessRole |
|---|---|
| Panel, DockArea, DockStack, DockPanel, DockFrame, PropertyGrid | Group |
| Label | Text |
| Button, ToolButton | Button |
| Window | Window |
| Image | Image |
| Checkbox | Checkbox |
| Radio | Radio |
| Slider | Slider |
| ProgressBar | ProgressBar |
| TextField | TextField |
| TextEdit | TextArea |
| Dropdown | ComboBox |
| ScrollArea | ScrollArea |
| Separator | Separator |
| Popup | Group |
| Tooltip | Tooltip |
| Menu | Menu |
| MenuItem | MenuItem |
| MenuBar | MenuBar |
| Toolbar | Toolbar |
| Splitter | Splitter |
| Dialog | Dialog |
| Toast | Status |
| ListView | List |
| TreeView | Tree |
| ViewItem | ListItem |
| TableView | Table |
| TableHeader | Row |
| GridView | Grid |
| TabBar | TabList |
| TabView | TabPanel |
| PropertyRow | Row |
| PropertyCategory | TreeItem |

- [ ] **Step 1: Write the failing tests** in `test_access_model.cpp`:
  - "AccessActions add and has round-trip every action";
  - "defaultAccessRole maps every Role in the table" (one CHECK per row);
  - "the default description of a plain widget uses label tooltip and state";
  - "an accessible name override wins over the description";
  - "a role override wins and clearing it restores the default";
  - "setAccessibilityHidden is reported and default false";
  - "the default Activate action calls activate once and only when enabled" (a test widget subclass counting `activate`).
- [ ] **Step 2: Run** `widgetbox_core_tests -sf="*test_access_model.cpp"`. Expected: FAIL to compile.
- [ ] **Step 3: Implement.** `src/core/accessibility.cpp` holds the table, `accessRoleName`, `AccessActions`, and the Widget members.
- [ ] **Step 4: Run** the file, then the whole `widgetbox_core_tests`. Expected: PASS, with every existing test unchanged.
- [ ] **Step 5: Commit** `feat(core): accessibility model and the widget description API`.

---

### Task 2: The lazy tree, the bridge, batched events and action routing

**Files:**
- Create:
  - `src/core/access_tree.cpp`
  - `src/core/access_tree_builder.hpp`
  - `tests/core/test_access_tree.cpp`
  - `tests/alloc/test_alloc_access.cpp`
  - `tests/common/recording_access_bridge.hpp`
- Modify:
  - `include/widgetbox/accessibility.hpp` (adds the tree and the bridge)
  - `include/widgetbox/backend.hpp` (a forward declaration only, if needed)
  - `include/widgetbox/context.hpp` (API, plus the documented update order at about :780-808)
  - `src/core/context.cpp` (the flush step after `sendTextInputArea`)

**Interfaces:**
- Consumes: Task 1.
- Produces (`accessibility.hpp`):
```cpp
struct AccessNode {
    AccessNodeId id, parent;      // the root's parent is {}
    WindowId window{};
    AccessInfo info;
    Rect rect;                    // window units, after transforms (mapRectToWindow)
    std::vector<AccessNodeId> children;  // reading order
};
struct AccessEvent {
    enum class Kind : std::uint8_t {
        TreeChanged, NodeChanged, ValueChanged, FocusChanged, Announcement, ScreenChanged
    };
    Kind kind;
    WindowId window{};
    AccessNodeId node{};          // the subtree root for TreeChanged
    std::string_view text;        // Announcement only; valid during the call
    AccessLive live = AccessLive::Off;
};
class AccessTree {
public:
    std::span<const WindowId> windows() const;               // OS and world-screen windows
    const AccessNode* root(WindowId w) const;
    // A part that is not in the tree yet (an off-screen virtual row) is described on demand
    // and kept until the next flush.
    const AccessNode* node(AccessNodeId id);
    std::optional<AccessNodeId> hitTest(WindowId w, Vec2 windowPoint) const;  // innermost
    std::optional<AccessNodeId> focus() const;
    std::string dump(WindowId w) const;  // one line per node: indent, role, "name", value, states
};
class AccessibilityBridge {
public:
    virtual ~AccessibilityBridge() = default;
    // Host thread, at the end of update(), inside a DispatchGuard. Must not change widgets.
    virtual void accessibilityEvents(AccessTree& tree, std::span<const AccessEvent> events) = 0;
};
```
- Produces (`Context`):
  - `void setAccessibilityBridge(AccessibilityBridge*)` (not owned; null clears) and `AccessibilityBridge* accessibilityBridge() const`.
  - `void setScreenReaderActive(bool)` and `bool screenReaderActive() const`. These are host-thread only. The native poll calls them, and tests call them directly.
  - `AccessTree* accessibilityTree()`. It is null unless a bridge is installed and a reader is active. The tree is built when both become true, before the next flush, and freed when either becomes false.
  - `bool requestAccessibilityAction(AccessNodeId, AccessAction, AccessArgs = {})`.
    - It returns false when the node is not in the tree, or does not list the action.
    - Otherwise it queues the action. The action runs in the next `update()` inside a `DispatchGuard`, through `performAccessibilityAction` or `performAccessibilityPartAction`, and then wakes the host.
    - A widget that is gone, or pending removal, by then is a no-op.
  - `void announce(std::string text, AccessLive live = AccessLive::Polite)`. It is queued and becomes an `Announcement` event at the next flush. With no active tree it is dropped and allocates nothing.
  - `std::string dumpAccessibilityTree(WindowId) const`. It builds a temporary tree when none is active, for debugging.

**Rules the builder implements** (`detail::AccessTreeBuilder`):
- **Windows:** one root per `Context::windows()` entry whose root widget is shown. The root's role is Window and its name is the window title.
- **Excluded widgets:** a widget is excluded with its subtree when any of these holds:
  - it is not visible, or not drawn;
  - it is pending removal;
  - `accessibilityHidden()` is set;
  - it is outside the window's modal region while a modal is active (the same test as keyboard reach).
- **Collapsed containers:** a child-bearing widget whose description is `Generic`, has no name and has no actions is collapsed: its children join its parent. Such a widget with no children (a `Spacer`) is excluded.
- **The overlay** (popups, menus, toasts, dialogs) is walked after the content, in z-order.
- **Parts:** `accessibilityPartCount()` parts become children with `part = i + 1`. When `accessibilityHidesChildren()` is set, child widgets are skipped. For a virtualised view, the parts are only the realised rows (Task 6), and `node()` describes any other row on demand.
- **When nodes are re-described:**
  - Every node of a window is re-described at the flush when the window's `needsRedraw()` is true, or when a widget in it called `notifyAccessibilityChanged()`.
  - Each new `AccessInfo` and rect is compared with the stored one. The flush then emits:
    - `NodeChanged` (or `ValueChanged` when only `value`/`range` changed);
    - `TreeChanged` for a parent whose child list changed;
    - `FocusChanged` when the focused node changed;
    - `ScreenChanged` when the modal state of a window changed.
  - A window that does not redraw costs nothing.
- **Value throttle:** a node's `ValueChanged` event is sent at most once every 0.5 s of `Context::time()`. A change inside the window is held, and sent when the window ends.
  - If no frame comes, a one-shot timer, created only while a value is pending, wakes the context and delivers it.
  - `NodeChanged` and the other events are not throttled.
- **Live regions:** a node whose `info.live != Off`, when it is created or its name or value changes, also produces an `Announcement` with its name and value joined by ". ".
- **Storage is reused** (vectors and strings keep their capacity). With the tree active, a frame whose descriptions do not change allocates nothing.

- [ ] **Step 1: Write the failing tests.** `recording_access_bridge.hpp` defines `RecordingAccessBridge`, which records the events and copies `text`. `test_access_tree.cpp` has these cases:
  - "no bridge means no tree and no work"
  - "an inactive bridge means no tree"
  - "activating builds the tree with one root per shown window"
  - "turning the reader off frees the tree"
  - "hidden invisible and pending-removal widgets are absent"
  - "an unnamed generic container is collapsed into its parent"
  - "nodes outside the modal region are not in the tree" (opening and closing a modal Dialog emits ScreenChanged both times)
  - "a label text change emits one NodeChanged"
  - "a value-only change emits ValueChanged"
  - "adding a child emits TreeChanged for the parent"
  - "focus moves emit FocusChanged"
  - "an idle window flushes nothing and needs no redraw" (with the bridge active, `needsRedraw() == false` and `timeUntilNextTimer() == nullopt` after settling)
  - "value changes inside 0.5 s are coalesced into one event" (an injected clock: 10 changes in 0.4 s give one event at the window's end)
  - "a throttled value change is delivered after the window though the app is idle" (`timeUntilNextTimer()` is set while pending and cleared after delivery)
  - "a live node announces on creation and on change"
  - "announce queues one Announcement"
  - "requestAccessibilityAction rejects unknown nodes and unlisted actions"
  - "an action runs in the next update inside a DispatchGuard"
  - "an action on a widget destroyed before the update is a no-op"
  - "an action whose handler destroys its widget is safe" (Button::clicked removes the button; ASan/UBSan clean)
  - "hitTest returns the innermost node"
  - "a transformed widget's rect is mapped to the window"
  - "node describes an on-demand part and keeps it until the next flush"
  - "dumpAccessibilityTree works with no bridge"

  `tests/alloc/test_alloc_access.cpp` has three cases, all using the 4d warm-up pattern:
  - "the reference HUD allocates nothing with an inactive bridge installed";
  - "an active tree allocates nothing on frames whose descriptions do not change";
  - "describing a widget with no overrides allocates nothing".
- [ ] **Step 2: Run** both files. Expected: FAIL to compile.
- [ ] **Step 3: Implement.** The flush is a new step in `Context::update` after `sendTextInputArea()`, inside a `DispatchGuard`. Also update the documented order in context.hpp.
- [ ] **Step 4: Run:**
  - both files;
  - the full core and alloc suites;
  - the `tsan` job, for the `post` and `wake` path used by actions.

  Expected: PASS, with 0 "runtime error" and 0 "WARNING: ThreadSanitizer".
- [ ] **Step 5: Commit** `feat(core): lazy accessibility tree, batched bridge events and routed actions`.

---

### Task 3: Basic widgets and text fields

**Files:**
- Modify the `describeAccessibility` and `performAccessibilityAction` overrides, and their declarations, in:
  - `widgets.hpp` / `toggles.cpp`, `slider.cpp`, `progress_bar.cpp`, `dropdown.cpp`;
  - `text_field.hpp/.cpp`, `number_field.hpp/.cpp`, `combo_box.hpp/.cpp`;
  - `scroll_area.hpp/.cpp`.
- Test: `tests/core/test_access_widgets_basic.cpp`.

Every row of the table below is one test case, named "<Widget> exposes role name value states and actions". Every Activate, Increment or Decrement case also checks that the widget's user signal fired exactly as it does for the matching key. The rules:
- **Increment and Decrement** go through each widget's user path, the one its arrow keys use, never the silent setter.
- **SetText** on a text field goes through the same path as a paste of the whole text, so it is undoable and emits the edit signals.
- **SetSelection** maps to `setSelection`.

| Widget | AccessRole | name | value / range | states | actions |
|---|---|---|---|---|---|
| Label | Text | `text()` | - | - | - |
| Button | Button | `text()` (label overrides) | - | disabled | Activate (emits `clicked`) |
| Checkbox | Checkbox | `text()` | - | checkable, checked, mixed | Activate (toggles like Space) |
| Radio | Radio | `text()` | - | checkable, checked | Activate |
| Slider | Slider | label | range {min,max,value,step}; value text formatted as the slider shows it | - | Increment, Decrement (one step, like Right/Left) |
| ProgressBar | ProgressBar | label | range {0,1,value,0}; value "NN%"; indeterminate: no range, value "busy" | - | - |
| Dropdown | ComboBox | label | `selectedText()` | expandable, expanded = `isOpen()` | Activate, Expand (`open`), Collapse (`close`) |
| Dropdown's internal items | ListItem | item text | - | selectable, selected | Activate (selects, like Enter) |
| TextField | TextField | label or placeholder | `text()`; selection = caret and anchor | readOnly, focused; password: value "", `states.password` | Focus, SetText, SetSelection |
| NumberField | SpinButton | label | range {min,max,value,step}; value = shown text | mixed | Increment, Decrement, SetText |
| ComboBox | ComboBox | label | `text()` | expandable, expanded | Expand, Collapse, SetText |
| DragLabel | Text | its text | - | - | - |
| Image | Image | label (empty: excluded unless named) | - | - | - |
| Separator | Separator | - | - | - | - |
| ScrollArea | ScrollArea | label | - | - | ScrollForward, ScrollBackward (one page, as PageDown/PageUp) when it can scroll that way |

- [ ] **Step 1: Write the failing tests.** Write one case per row, plus "a password field exposes no text" and "SetText on a TextField is one undo step".
- [ ] **Step 2: Run.** Expected: FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the file and the full core suite. Expected: PASS.
- [ ] **Step 5: Commit** `feat(core): accessibility for the basic widgets and text fields`.

---

### Task 4: Overlays, editor chrome, docking, the property grid and the colour picker

**Files:**
- Modify the overrides in `popup`, `menu`, `toolbar`, `splitter`, `tab_bar`, `dialog`, `file_dialog`, `toast`, `dock_space`, `property_grid`, `color_picker` and `text_find_bar` (headers and .cpp).
- Test: `tests/core/test_access_widgets_chrome.cpp`.

Each row below is one test case, with the same naming and signal checks as in Task 3. A "part" is a virtual child (Task 1 part API) for something that is drawn, not a widget.

| Widget | AccessRole | name / value | states | actions |
|---|---|---|---|---|
| Popup | Group | label | - | Dismiss (close) |
| Tooltip | Tooltip | its text | - | - |
| Menu | Menu | - | - | Dismiss |
| MenuItem | MenuItem | `text()`; description = `shortcutText()` | disabled, checkable/checked (from the Command), expandable/expanded (submenu) | Activate; Expand opens the submenu |
| MenuBar / MenuBarItem | MenuBar / MenuItem | text | expanded | Activate |
| Toolbar / ToolButton / ToolbarOverflow | Toolbar / Button / Button | Command text (tooltip as description) | disabled, checked | Activate |
| Splitter | Splitter, with one part per handle | handle: AccessRole Slider, name "Splitter handle N", range {0, total, position, step} | - | parts: Increment, Decrement (as the handle's arrow keys) |
| TabBar | TabList, with one part per tab | tab: AccessRole Tab, name = tab title, rowIndex = i | selectable, selected = current | parts: Activate (same path as a click: emits the change signal) |
| TabView | TabPanel | current tab title | - | - |
| Dialog / FileDialog | Dialog | `title()` | modal | Dismiss (`reject`) |
| Toast | Status | its text | live Polite | Dismiss (`close`); its action Button stays a Button |
| DockPanel | Group | `title()` | - | Activate (as now) |
| PropertyRow | Row | desc name; value = editor text | readOnly, mixed, expandable/expanded | Expand, Collapse |
| PropertyCategory | TreeItem | `name()` | expandable, expanded | Expand, Collapse, Activate |
| ColorPicker | Group | label | - | - |
| ColorArea | Slider | "Saturation and value"; value "S NN%, V NN%" | - | Increment, Decrement (value axis, as arrow keys) |
| ColorStrip | Slider | "Hue" or "Alpha"; range | - | Increment, Decrement |
| ColorButton / SwatchButton | Button | label ("Swatch", "Original", "Current") plus a hex value | expanded = `isOpen()` | Activate |
| TextFindBar | Toolbar | "Find" | - | - |

- [ ] **Step 1: Write the failing tests.** One case per row, plus:
  - "an open menu is reachable and the content behind a modal dialog is not";
  - "a toast announces its text once".
- [ ] **Step 2: Run.** Expected: FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run.** Expected: PASS, with the full core suite unchanged.
- [ ] **Step 5: Commit** `feat(core): accessibility for overlays, editor chrome, docking, properties and colour`.

---

### Task 5: TextEdit and the code editor

**Files:**
- Modify: `text_edit.hpp`, `src/core/text_edit.cpp`, `include/widgetbox/code/code_editor.hpp`, `src/code/code_editor.cpp`.
- Test: `tests/core/test_access_text_edit.cpp`.

**Rules:**
- `TextEdit` describes itself as follows:
  - role TextArea, `states.multiline`, readOnly;
  - name from its label;
  - value = the whole document.
- Its value is copied only when the document's revision changed since the last description. Per frame there is one integer compare. Document this cost in a header comment.
- The selection is the primary selection's caret and anchor, as UTF-8 byte offsets.
- Actions:
  - SetText replaces the document in one undo step through the edit path;
  - SetSelection sets the primary selection;
  - ScrollForward and ScrollBackward page through the document.
- The code editor:
  - When a completion list is open, it is a List with its rows as parts (ListItem; selected = current).
  - Hover and signature popups are Tooltip nodes.
  - The gutter is excluded (decorative).

- [ ] **Step 1: Write the failing tests:**
  - "a TextEdit exposes its document and selection";
  - "an unchanged document is not copied again" (counted with a test hook: the number of value copies);
  - "SetText is one undo step";
  - "SetSelection moves the caret";
  - "a read-only TextEdit lists no SetText";
  - "an open completion list exposes its rows".
- [ ] **Step 2: Run.** Expected: FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run.** Expected: PASS.
- [ ] **Step 5: Commit** `feat(core): accessibility for TextEdit and the code editor`.

---

### Task 6: Virtualised views

**Files:**
- Modify: `item_view.hpp`, `src/core/item_view.cpp`, `list_view`, `tree_view`, `grid_view` and `table_view` (headers and .cpp).
- Test: `tests/core/test_access_views.cpp`.

**Rules:**
- **ItemView:**
  - `accessibilityHidesChildren()` is true, because the bound `ViewItem` widgets are replaced by parts.
  - `accessibilityPartCount()` equals the realised range's size. Part i is realised row `first + i`.
  - The view's own info:
    - its role (List, Tree, Grid or Table);
    - `rowCount = count()`, and `columnCount` from the table or grid columns;
    - ScrollForward and ScrollBackward when it can scroll.
  - `node()` for any row index, realised or not, describes it from the model through `itemText`. It never creates a widget.
- **Rows:**
  - Role: ListItem; TreeItem for a tree, with `level = depthAt(i) + 1`, expandable and expanded; Row for a table.
  - name = column 0 text; `rowIndex`.
  - States: selectable, selected = `isSelected(key)`, focused = current.
  - Actions: Activate (same as Enter: emits `activated`), Focus (`setCurrent`), Expand and Collapse for a tree. ScrollForward on a row is `scrollToIndex`.
- **Tables:**
  - A row has one part per visible column: role Cell, name = cell text, columnIndex.
  - The TableHeader has one ColumnHeader part per visible column. Its value is "ascending" or "descending" for the sort column, and Activate sorts as a click does.
- **Rects:** part rects come from `itemRect(i)`.

- [ ] **Step 1: Write the failing tests:**
  - "a list exposes its full row count without binding more rows" (a 100000-row model: `rowCount == 100000`, the number of bound items is unchanged);
  - "an off-screen row is described on demand from the model";
  - "Activate on a row emits activated once";
  - "a tree row reports level and expansion and Expand expands it";
  - "a table row exposes cells and the header exposes sort state";
  - "ScrollForward reveals the next page";
  - "ViewItem widgets do not appear twice".
- [ ] **Step 2: Run.** Expected: FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run.** Expected: PASS.
- [ ] **Step 5: Commit** `feat(core): accessibility for virtualised list, tree, grid and table views`.

---

### Task 7: Game widgets, world UI and the HUD budget with a reader

**Files:**
- Modify: `hud.hpp/.cpp`, `crosshair`, `minimap`, `button_prompt`, `touch_controls`, `screen_stack`, `world_screen.hpp/.cpp`, `transients`.
- Modify: `tests/bench/hud_bench.cpp`.
- Test: `tests/core/test_access_game.cpp`, plus a case added to `tests/alloc/test_alloc_access.cpp`.

| Widget | AccessRole | name / value | notes |
|---|---|---|---|
| ValueBar | ProgressBar | label; range {min,max,value} | value events throttled by Task 2 |
| Counter | Text | label; value `displayedText()` | throttled |
| Crosshair | - | - | hidden by default (`setAccessibilityHidden(true)` in its constructor) |
| Minimap | Image | label or "Map"; value "heading N degrees" | - |
| Compass | Text | "Compass"; value "heading N degrees" | - |
| ButtonPrompt | Image | `accessibleName()` | the existing method feeds the description |
| TouchButton | Button | `label()` | Activate emits `pressed` then `released`, as a tap does |
| VirtualStick | Group | "Movement stick" | no actions; documented as unmapped |
| ScreenStack | Group | - | Dismiss pops when `depth() > 1` |
| TransientLayer | - | - | hidden by default (decorative) |

- **World UI:**
  - `WorldAnchorLayer` children map through `mapRectToWindow` as before.
  - A `WorldScreen` gets:
    ```cpp
    void setAccessibilityProjection(WindowId host, std::function<std::optional<Rect>(Rect uiRect)> project);
    ```
    - `project` maps a rect in the world screen's UI units to a rect in the host window's units, using the same projection the host uses for pointer injection.
    - With a projection, the world screen's tree hangs under the host window's root, and its nodes have projected rects. A nullopt rect means "off screen": the node stays navigable with an empty rect.
    - Without one, the tree is still exposed under the first OS window with empty rects (navigable by swipe, not by touch), as documented.
- **HUD budget with a reader:**
  - The alloc case "the reference HUD allocates nothing with an active reader" runs `buildReferenceHud` with `RecordingAccessBridge` active, through warm-up and measured frames.
  - `hud_bench` runs a second pass with the bridge active and prints `hud-bench-a11y frames=600 mean_us= p99_us= max_us=`. The CI log shows it, but it does not gate, which matches the existing bench.

- [ ] **Step 1: Write the failing tests:**
  - one per table row;
  - "a world screen with a projection hangs under its host with projected rects";
  - "a world screen without one is still reachable";
  - "decorative transients are absent";
  - the alloc case.
- [ ] **Step 2: Run.** Expected: FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the file, the alloc suite and `widgetbox_hud_bench`. Expected: PASS. Both bench lines are printed. Report the numbers.
- [ ] **Step 5: Commit** `feat(core): accessibility for game widgets and world UI, HUD budget with a reader`.

---

### Task 8: The native accessibility source and the shared platform mappings

**Files:**
- Create:
  - `src/native/access_map.hpp` / `.cpp` (pure, compiled on every platform)
  - `src/native/access_snapshot.hpp` / `.cpp` (pure)
  - `tests/native/test_access_map.cpp`
  - `tests/native/test_access_snapshot.cpp`
- Modify:
  - `include/widgetbox/native.hpp`: `AccessibilityBridge* Platform::accessibility()`, which is null on platforms without a bridge (every platform but Android and iOS in 4e).
  - `src/native/native_detail.hpp`: `makeAccessSource`, `Shared` (pending reader state and pending actions), `detail::forceScreenReaderForTesting(Platform&, bool)`.
  - `src/native/native.cpp`, `src/native/CMakeLists.txt`.
  - `src/sdl3/app.cpp`: `initNative` sets the bridge when the app has none; `~Impl` clears it before resetting the Platform.

**Interfaces (Produces, `namespace wb::native::detail`):**
```cpp
// Android
std::string_view androidClassName(AccessRole r);   // table below; unmapped -> "android.view.View"
std::uint32_t androidActions(const AccessActions& a); // AccessibilityNodeInfo.ACTION_* bits
std::optional<AccessAction> fromAndroidAction(int action);
// iOS
struct IosTraits { bool button, adjustable, selected, notEnabled, staticText, image, updatesFrequently,
                   tabBar, header, keyboardKey; };
IosTraits iosTraits(const AccessInfo& info);
// Ids: stable positive ints per live node, never 0 or -1 (View.NO_ID / HOST_VIEW_ID).
class AccessIdMap {
public:
    int idFor(AccessNodeId id);              // assigns on first use
    std::optional<AccessNodeId> nodeFor(int virtualId) const;
    void forget(AccessNodeId id);
};
// The immutable Android snapshot of one window, built on the host thread at flush.
struct AccessSnapshotNode {
    int id, parent;
    AccessInfo info;
    std::array<int, 4> rectPx;  // window units * dpiScale, rounded
    std::vector<int> children;
};
struct AccessSnapshot {
    std::vector<AccessSnapshotNode> nodes;
    int focus = -1;
    const AccessSnapshotNode* find(int id) const;
    int hitTest(int xPx, int yPx) const;
};
std::shared_ptr<const AccessSnapshot> buildSnapshot(AccessTree&, WindowId, float dpiScale, AccessIdMap&);
```
Android class table:
| AccessRole | Android class |
|---|---|
| Button | android.widget.Button |
| Checkbox | android.widget.CheckBox |
| Radio | android.widget.RadioButton |
| Slider | android.widget.SeekBar |
| SpinButton, TextField, TextArea | android.widget.EditText |
| ProgressBar | android.widget.ProgressBar |
| ComboBox | android.widget.Spinner |
| List, Tree | android.widget.ListView |
| Grid, Table | android.widget.GridView |
| Image | android.widget.ImageView |
| ScrollArea | android.widget.ScrollView |
| Text, Status, Alert, Tooltip | android.widget.TextView |
| TabList | android.widget.TabWidget |
| Group, Dialog, Window, Toolbar, Menu, MenuBar, TabPanel | android.view.ViewGroup |
| every other role | android.view.View |

Any action with no Android equivalent is documented in Task 11's guide.

- [ ] **Step 1: Write the failing tests:**
  - "every AccessRole has an Android class";
  - "android actions round-trip";
  - "iOS traits for a button, a slider, a disabled checkbox and a selected tab";
  - "ids are stable, positive and not reused while live";
  - "a snapshot holds the window's nodes with pixel rects";
  - "a snapshot hit test returns the innermost node";
  - "the App installs and clears the bridge" (in `tests/sdl3/test_app.cpp`: with the native module, `ctx.accessibilityBridge()` equals `platform.accessibility()` on Android and iOS builds, and is null elsewhere; an app-set bridge is kept);
  - "snapshots are published and read across threads" (a reader thread copies the published `shared_ptr` under the mutex while the host publishes; run it under the TSan job).
- [ ] **Step 2: Run.** Expected: FAIL.
- [ ] **Step 3: Implement.** The mappings and the snapshot are pure C++. The bridge object lives in the Source. On Android it publishes snapshots; on iOS it forwards events to `access_ios.mm` (Task 10).
- [ ] **Step 4: Run:** the native and sdl3 suites, `tsan` and `nocode`. Expected: PASS.
- [ ] **Step 5: Commit** `feat(native): accessibility source, platform mappings and the Android snapshot`.

---

### Task 9: The Android TalkBack bridge

**Files:**
- Create:
  - `platform/android/app/src/main/java/org/widgetbox/app/WidgetBoxSurface.java`
  - `platform/android/app/src/main/java/org/widgetbox/app/WidgetBoxAccessibility.java`
- Modify:
  - `WidgetBoxActivity.java`: override `createSDLSurface` to return a `WidgetBoxSurface`.
  - `WidgetBoxNative.java`: the accessibility state listener and the event hop.
  - `src/native/android.cpp`: natives, events, state.
  - `tests/mobile/smoke_app.cpp`
  - `tools/mobile/android_smoke.sh`

**Behaviour:**
- `WidgetBoxSurface extends SDLSurface`. Its constructor calls SDL's protected constructor. It overrides:
  - `getAccessibilityNodeProvider()`, which returns the provider once the native side has started, and null before;
  - `dispatchHoverEvent(MotionEvent)`. While touch exploration is on, a finger hover goes to the provider's hit test, which sends `TYPE_VIEW_HOVER_ENTER`/`EXIT` for the virtual node. Otherwise it calls `super`.
- `WidgetBoxAccessibility extends AccessibilityNodeProvider`:
  - `createAccessibilityNodeInfo(int)`:
    - `HOST_VIEW_ID` gives the host node, with the window root's children as virtual children.
    - Any other id is built from the JNI reads below:
      - class name from `androidClassName`;
      - text or content description: name, and value for text roles;
      - `setPassword`, checkable/checked, enabled, focusable/focused, selected;
      - `RangeInfo` from `info.range`;
      - `CollectionInfo` and `CollectionItemInfo` from the row and column fields;
      - `setLiveRegion` (Polite → `ACCESSIBILITY_LIVE_REGION_POLITE`);
      - `setTextSelection`;
      - `setBoundsInParent` and `setBoundsInScreen` (the latter adds the view's location on screen);
      - actions from `androidActions`.
  - `performAction(int, int, Bundle)`:
    - `ACTION_ACCESSIBILITY_FOCUS` and `ACTION_CLEAR_ACCESSIBILITY_FOCUS` are handled in Java (`sendEventForVirtualView`).
    - Every other action goes to `a11yAction`, which queues `requestAccessibilityAction` for the host. It returns the native result.
  - `findFocus(int)`: input focus is the snapshot's focus.
- **JNI natives**, registered with the existing ones; each reads the latest published snapshot under its mutex:
  - `int[] a11yNode(long, int id)`: parent, role, packed states, actions, rect, row and column fields, selection; null when absent;
  - `String[] a11yText(long, int id)`: name, description, value;
  - `int[] a11yChildren(long, int id)`;
  - `float[] a11yRange(long, int id)`;
  - `int a11yHit(long, int x, int y)`;
  - `boolean a11yAction(long, int id, int action, String text, int a, int b)`;
  - `void onA11yState(long, boolean enabled)`.
- **Events:**
  - The host flush publishes a new snapshot, then calls `WidgetBoxNative.a11yEvents(int[] kinds, int[] ids, String[] texts)`. Java hops to the UI thread and sends:
    - `TYPE_WINDOW_CONTENT_CHANGED` (subtree or text) for Tree, Node and Value changes;
    - `TYPE_VIEW_FOCUSED` for a focus change;
    - `announceForAccessibility` for an announcement;
    - `TYPE_WINDOW_STATE_CHANGED` for a screen change.
  - When a provider call needs a node that the latest snapshot does not have yet, Java returns null. TalkBack re-queries after the content-changed event.
- **Active state:**
  - Active is `AccessibilityManager.isEnabled()`, which is true for any enabled service, so UiAutomation (`uiautomator dump`) counts as active.
  - The state listener calls `onA11yState`, which is applied at the next `poll()` with a wake.
  - The UI thread never touches the `Context`.
- **Re-creation:** the new activity's `createSDLSurface` builds a new `WidgetBoxSurface`. The native side re-publishes on the next flush, and the provider holds no per-activity state.
- **Smoke, plain run (every push):**
  - The smoke app's main page gains a `Slider` labelled "Smoke slider". The existing "Tap" button keeps its name.
  - The app logs `WB_SMOKE a11y-button-rect=l,t,r,b` in pixels.
  - The new step dumps the tree with `ui_dump`. It requires:
    - a node with `class="android.widget.Button"` and `text="Tap"`, whose bounds are within 2 px of the logged rect;
    - a node with `class="android.widget.SeekBar"`;
    - a node with `text="WidgetBox smoke"`.
- **Smoke, extended:** after the existing density re-creation step, dump again and require the same three nodes in the re-created activity.

- [ ] **Step 1: Write the failing expectations** in `android_smoke.sh`, plus a host test in `tests/native/test_access_snapshot.cpp`: "a11yNode packing round-trips through the pure packer". The packer is `std::vector<int> packAndroidNode(const AccessSnapshotNode&)`, with an inverse `unpackAndroidNode` for the test, in `access_snapshot.cpp`; the JNI layer only copies arrays.
- [ ] **Step 2: Run** `cmake -DJOB=android -P tools/ci/run.cmake`. Expected: FAIL at the accessibility step. Record the line.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run:**
  - the plain and the `-DEXTENDED=ON` Android jobs;
  - the native suite;
  - `nocode`.

  Expected: PASS. Manual TalkBack is **not run** (the CI image has no TalkBack); it goes on the Task 11 checklist.
- [ ] **Step 5: Commit** `feat(android): TalkBack through a node provider on the SDL surface`.

---

### Task 10: The iOS VoiceOver bridge

**Files:**
- Create: `src/native/access_ios.mm`.
- Modify: `src/native/CMakeLists.txt` (iOS only), `native.cpp`, `tests/mobile/smoke_app.cpp`, `tools/mobile/ios_smoke.sh`.

**Behaviour:**
- **Elements:**
  - `WBAccessElement : UIAccessibilityElement` holds an `AccessNodeId` and a `__weak` back-pointer to the bridge. Its getters read the live tree on the main thread, which is the host thread: label = name, value = value, hint = description, traits from `iosTraits`, frame from the node rect.
  - Rects are mapped to view points by the window's units-to-points ratio, then through `UIAccessibilityConvertFrameToScreenCoordinates`.
- **SDL's view:**
  - The view's `accessibilityElements` is set to the window's nodes in reading order, flattened. Collapsed containers contribute no element; parts and rows do.
  - It is rebuilt on a `TreeChanged` or `ScreenChanged` event; `NodeChanged` needs no rebuild.
  - `ScreenChanged` posts `UIAccessibilityScreenChangedNotification`; `TreeChanged` posts `LayoutChanged`; an `Announcement` posts `UIAccessibilityAnnouncementNotification`.
- **Actions:**
  - `accessibilityActivate` → Activate;
  - `accessibilityIncrement` / `accessibilityDecrement`;
  - `accessibilityScroll:` → ScrollForward or ScrollBackward;
  - `accessibilityPerformEscape` → Dismiss;
  - Expand, Collapse and ShowMenu → `UIAccessibilityCustomAction`s named "Expand", "Collapse" and "Menu".

  Each returns the result of `requestAccessibilityAction`.
- **Text:** a text field's value is read. Editing goes through the normal keyboard after Activate focuses the field. Character navigation inside the field is a documented limit for 4e (no `UITextInput`).
- **Active state:** `UIAccessibilityIsVoiceOverRunning() || UIAccessibilityIsSwitchControlRunning()`, plus their status notifications.
- **Test hook:** `detail::forceScreenReaderForTesting` marks the reader active.
- **Smoke, extended:** `--wb-smoke-a11y` forces the reader on. After two frames the app logs `WB_SMOKE a11y-elements=<n> first="<label of element 0>" tap=<0|1>`, read back from the view's real `accessibilityElements` array. `ios_smoke.sh` requires n ≥ 3 and `tap=1`, meaning an element labelled "Tap" exists.

- [ ] **Step 1: Write the failing expectations** in `ios_smoke.sh`, plus a Linux test in `test_access_map.cpp`: "the flattened iOS element order skips collapsed containers". The ordering function is pure and lives in `access_map.cpp`.
- [ ] **Step 2: Run** the native suite. Expected: FAIL to compile.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the native and sdl3 suites and `nocode`. Expected: PASS. iOS is **not run** (CI only). The extended `ios` job must show `a11y-elements=` with `tap=1`.
- [ ] **Step 5: Commit** `feat(native): VoiceOver through accessibility elements on the SDL view`.

---

### Task 11: The example tree walk, guides and notes

**Files:**
- Modify:
  - `src/sdl3/app.cpp` (the `WIDGETBOX_APP_A11Y_CHECK` hook)
  - `examples/CMakeLists.txt` (set it for every example smoke test)
  - the examples' UI code, wherever the walk finds a nameless interactive node
  - `tests/examples/game_ui/` (an in-process walk)
  - `docs/guides/accessibility.md` (new)
  - `docs/guides/mobile.md` (§10 checklist, §15)
  - `docs/guides/embedding-sdl3.md`
  - `docs/guides/hud.md` or `game-ui.md` (hiding decorative widgets)
  - `docs/superpowers/notes/2026-10-21-layer1a-followups.md` ("## From Layer 4e")
  - `README.md`

**The walk:**
- With `WIDGETBOX_APP_A11Y_CHECK=1`, `wb::App` installs an internal checking bridge and marks the reader active.
- After the smoke iterations it walks every window's tree. Every node that is focusable, or has any action, must have a non-empty name and a role other than Generic.
- Each failure logs `wb::App: a11y: <role> at <path> has no name` and makes the exit code 3.
- `examples/CMakeLists.txt` adds the variable to every example ctest's ENVIRONMENT. The game_ui test walks the game UI tree in-process with the same rule.

**Docs:**
- `accessibility.md`:
  - the model, and the custom-widget API with a worked example;
  - parts and virtual rows;
  - hiding decorative subtrees;
  - live regions and `announce`;
  - the world-screen projection;
  - the cost rules: zero cost while inactive, the 0.5 s value throttle, and TextEdit copies only on change;
  - the role-mapping tables for Android and iOS, with the unmapped cases;
  - the debug dump.
- `mobile.md` §10: a manual per-release checklist for TalkBack and VoiceOver, one line each:
  - swipe through the smoke app;
  - activate Tap;
  - adjust the slider;
  - edit a text field;
  - scroll a list;
  - hear a toast;
  - open and dismiss a dialog.
- `embedding-sdl3.md`: an embedded host calls `ctx.setAccessibilityBridge(platform.accessibility())` after `attach`, and clears it before destroying the Platform.
- Followups:
  - what shipped;
  - the rulings;
  - open items:
    - the desktop bridges (4f);
    - iOS character navigation (`UITextInput`);
    - the uv-to-screen projection that hosts must supply;
    - the R8 keep rule, which now also covers `WidgetBoxSurface` and `WidgetBoxAccessibility` (the existing `-keep class org.widgetbox.app.** { *; }` already does).
- README: one line.

- [ ] **Step 1: Write the failing check.** Turn the variable on in `examples/CMakeLists.txt`, then run the example ctests. Expected: FAIL, listing the nameless nodes, or PASS if there are none. Record the list.
- [ ] **Step 2: Fix every listed node** with `setAccessibleName`, or with a label where the widget shows text.
- [ ] **Step 3: Run** the `default` and `nocode` jobs. Expected: PASS with 0 "runtime error". Check every API named in the docs against the headers.
- [ ] **Step 4: Commit:**
  - the code: `feat(examples): every example passes the accessibility walk`;
  - the docs: `docs: accessibility guide, TalkBack and VoiceOver checklist, embedding [skip ci]`.
