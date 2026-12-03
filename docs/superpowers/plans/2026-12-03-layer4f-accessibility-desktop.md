# Layer 4f: Desktop Accessibility Bridges — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** the 4e accessibility tree reaches the desktop screen readers. Narrator and NVDA read it through Windows UI Automation, VoiceOver through macOS NSAccessibility, and Orca through Linux AT-SPI. Users can navigate, read, activate, adjust, scroll, and read and edit text, as on the phones. Spec §2 goal 7 and §6 ("Testing accessibility", "CI cost") cover this.

**Architecture:**
- **Nothing in the core changes.** Each bridge is a `Source` of `widgetbox::native` behind the existing `Platform::accessibility()`. `makeAccessSource` returns one on Windows, macOS and Linux as it does on Android and iOS, so `wb::App` and embedded hosts get it with no new call.
- **Windows and Linux read a snapshot.** UI Automation calls providers on its own threads, and AT-SPI's D-Bus calls are answered on the bridge's own thread. Both read the immutable per-window snapshot that the host thread publishes at each flush. This is 4e's Android design, generalised from `AndroidAccessOut` into `SnapshotAccessOut`. Actions are posted with `Shared::postAccessAction` and run in the next `update()`.
- **macOS reads the live tree.** AppKit asks on the main thread, which is the host thread, as on iOS. Elements are `NSAccessibilityElement`s on SDL's (or the host's) `NSView`, and form a real hierarchy (iOS's is flat).
- **Text** (caret, selection, character, word and line navigation) goes through one pure helper, `access_text`. It is shared by UIA's TextPattern, AT-SPI's Text interface and macOS's text attributes.
- **D-Bus is loaded at runtime** (`dlopen("libdbus-1.so.3")`) through a small function table. There are no libdbus headers or link dependency. If libdbus or a session bus is missing, there is no reader and nothing else changes.

**Tech Stack:**
- C++26.
- Win32 and COM with UI Automation provider interfaces (`uiautomationcore.h`, `uiautomationcoreapi.h`, plus `uiautomationclient.h` for the client test).
- Objective-C++ with AppKit `NSAccessibility`.
- libdbus-1, loaded at runtime, speaking the AT-SPI 2 D-Bus protocol.
- doctest. A private `dbus-run-session` hosts the Linux test, and in-process UIA and AppKit clients host the Windows and macOS tests.

**Spec:** `docs/superpowers/specs/2026-11-29-layer4-mobile-polish-design.md` (Layer 4f: §2 goal 7, §4, §5, §6, §8). The Layer 1–3 guarantees and the 4a–4e rulings still bind.

**Depends on:** 4e (main at 6c1217c). It provides:
- `AccessTree` and `AccessibilityBridge`;
- `AccessOut` and `makeAccessSource`;
- `AndroidAccessOut`, `AccessSnapshot`, `buildSnapshot` and `AccessIdMap`;
- the `access_map` helpers: `utf16Offset`, `utf8Offset`, `floatSafeRange`, `iosValueText`;
- `Shared::postAccessAction`, `postScreenReader` and `forceScreenReaderForTesting`.

## Global Constraints

- **Language and libraries:**
  - C++26, the subset all target compilers support.
  - The iOS 15 and NDK bans: no `std::filesystem`, `std::format`, `std::regex`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `std::expected` or `std::span::at`. Also no `std::atomic<std::shared_ptr>`.
  - MIT; ASCII-only public headers; `-Werror`; `wb_set_warnings` on every new target. doctest test names contain no `;`. No enumerator is named `None` (X11).
  - Public headers of `widgetbox::native` include no OS header. The bridges' OS code lives only in `src/native/access_win32.cpp`, `access_mac.mm` and `access_atspi.cpp`. Pure halves compile and are tested everywhere.
- **The core takes no OS calls.** No file under `include/` or `src/core/` changes in 4f, except doc comments. If one must, the task records a ruling.
- **No new dependency:**
  - Windows links `uiautomationcore`, `ole32`, `oleaut32` and `comctl32` (`SetWindowSubclass`), all in the SDK and MinGW.
  - Linux loads `libdbus-1.so.3` with `dlopen`. It includes no D-Bus header and links nothing new except `${CMAKE_DL_LIBS}`.
  - macOS uses AppKit, already linked.
- **Reader cost:** a desktop bridge builds no tree and does no per-frame work while no reader is active. The 4e alloc tests keep passing unchanged.
  - **What marks a reader active:**
    - the platform's own screen-reader flag: Windows `SPI_GETSCREENREADER`; macOS `NSWorkspace.voiceOverEnabled`; Linux `org.a11y.Status.ScreenReaderEnabled`;
    - or the first time an assistive client asks for the window's tree: Windows `WM_GETOBJECT` with `UiaRootObjectId`; macOS `accessibilityChildren` on the attached view; Linux any method call on a node object.
  - **What clears it:** the platform flag turning false, as seen by the next `refresh()` or a notification. Until then a query-activated reader stays active.
  - **The first query answers with the root only.** The next flush publishes the tree and sends a structure-changed event.
- **Threads:**
  - The `Context` is touched only on the host thread.
  - UIA provider methods and the AT-SPI thread read snapshots (`SnapshotAccessOut::snapshot`) and post actions and reader state through `Shared`. They never touch the `Context`, the tree or widgets.
  - Everything is TSan-clean (the tsan job runs the AT-SPI test).
- **Nothing polls.**
  - The AT-SPI thread blocks in `poll()` on its connections' fds and an `eventfd`, which wakes it for outgoing signals and shutdown, with no timeout.
  - Windows raises events from the host thread at flush time.
- **Traps CI has already caught:**
  - No range-for over a member or `.at()` of a temporary (clang-20 `-Wdangling-gsl`).
  - No `int += bool` (MSVC). No `%zu` in `SDL_Log` (MinGW).
  - The `-Wshadow`, C4458 and `-Wshadow-uncaptured-local` family: never name a local after a member of any enclosing class.
  - No implicit narrowing.
  - Objective-C++ builds with `-fobjc-arc` and `OBJCXX_STANDARD 26`.
  - `<windows.h>` comes in with `WIN32_LEAN_AND_MEAN` and `NOMINMAX`, before the UIA headers. `#undef` nothing the core's headers use.
- **Local test jobs:**
  - `cmake -DJOB=<default|tsan|libcxx|nocode> -P tools/ci/run.cmake`. Iterate in `build-ci-default` with `widgetbox_native_tests -sf="*<file>.cpp"`.
  - `cmake -DJOB=wine -P tools/ci/run.cmake` (new in Task 4) cross-builds the core and native tests with MinGW and runs them under Wine. It uses a private `WINEPREFIX` inside its build directory and never the user's `~/.wine`.
  - macOS code cannot be compiled locally. It is checked by reading and by CI (see Execution note).
  - Tests never touch the developer's desktop session. No test reaches the real session or accessibility D-Bus (see Task 8), and the Wine job uses its own prefix.
- **Android and iOS are untouched.** If a task must touch `android.cpp`, `access_ios.mm` or the Java, it runs the Android job through `cmake -DJOB=android -P tools/ci/run.cmake` only. Never run a bare adb, and never touch the user's emulators or phone.
- **CI cost** (spec §6). Cheap checks join the existing jobs:
  - the AT-SPI test under `dbus-run-session` in the Linux jobs;
  - the UIA provider and client tests in both Windows jobs;
  - the in-process AppKit test in the macOS job.

  There is no new job and no new dispatch-only step.

## Review Focus

1. **A widget destroyed while a reader holds its element.**
   - A UIA client keeps a provider, an AT-SPI client keeps an object path, and VoiceOver keeps an element after the node's widget is gone (a closed dialog).
   - Every call must answer "element not available" (UIA `UIA_E_ELEMENTNOTAVAILABLE`, AT-SPI `org.freedesktop.DBus.Error.UnknownObject`, macOS `nil`/`NO`) and never crash or act.
   - The owner: Tasks 4, 6 and 9, each with an "element of a removed node" test.
2. **A window closing or the Platform being destroyed while a reader is mid-call.**
   - UIA: `UiaDisconnectProvider` on each live provider, and the subclass removed.
   - AT-SPI: the thread joined after its last reply, and the bus name released.
   - macOS: the elements detached from the view, and later getters returning nil.
   - The owner: Tasks 4, 6 and 9, each with a "detach while a client holds an element" test.
3. **Non-ASCII text and offsets.** Each API counts differently: UIA ranges step code points, AT-SPI offsets are code points, and macOS `NSRange` is UTF-16. A caret after "é" or an emoji must land on the same byte on every bridge. The owner: Task 2, with conversion and boundary tests over "aé😀b" and invalid UTF-8.
4. **High DPI and a scaled UI.** Rects must be correct when `dpiScale` is 1.5 or 2 and `userScale` is not 1. UIA bounding rectangles are screen pixels, AT-SPI extents are pixels, and macOS frames are screen points. The owner: Tasks 4, 6 and 9, each asserting one node's rect at scale 2 × userScale 1.25.
5. **No reader, no cost, even with D-Bus or UIA present.** A Linux session with an a11y bus but no Orca, and a Windows session with no client, must build no tree. The owner: Task 9, a test with `ScreenReaderEnabled=false` and no client call. Task 4, a test where the Context has no tree until `WM_GETOBJECT` arrives.

---

## File Structure

| File | Responsibility | Task |
|---|---|---|
| `src/native/access_snapshot.{hpp,cpp}` | `SnapshotAccessOut` (renamed from `AndroidAccessOut`, with options), `SnapshotEvent` | 1 |
| `src/native/access_text.{hpp,cpp}` | code-point and UTF-16 offsets, character, word and line boundaries over UTF-8 | 2 |
| `src/native/access_map_desktop.{hpp,cpp}` | UIA control types and properties, AT-SPI roles, states and interfaces, macOS roles and subroles | 3 |
| `src/native/access_win32.cpp` | UIA providers, the `WM_GETOBJECT` subclass, reader detection and events | 4, 5 |
| `src/native/access_mac.mm` | `NSAccessibilityElement` tree on the view, reader detection, notifications, text | 6, 7 |
| `src/native/dbus_loader.{hpp,cpp}` | the runtime libdbus function table and message helpers | 8 |
| `src/native/access_atspi.{hpp,cpp}` | AT-SPI: the bus, registration, the thread, interfaces and signals | 9, 10 |
| `src/native/access_source.{hpp,cpp}`, `CMakeLists.txt` | the platform choice in `makeAccessSource`, sources and links | 4, 6, 9 |
| `tests/native/test_access_text.cpp`, `test_access_map_desktop.cpp`, `test_access_win32.cpp`, `test_access_mac.mm`, `test_dbus_loader.cpp`, `test_access_atspi.cpp` | tests | each task |
| `tools/ci/run.cmake`, `tools/ci/mingw-w64.cmake`, `.github/workflows/ci.yml`, `tests/CMakeLists.txt` | the `wine` job, the dbus test wiring, and the apt `dbus` package | 4, 9, 11 |
| `docs/guides/accessibility.md`, `include/widgetbox/native.hpp` (comments), the followups notes | desktop sections, mapping tables, manual checklists | 11 |

---

### Task 1: SnapshotAccessOut, the platform-neutral snapshot publisher

**Files:**
- Modify: `src/native/access_snapshot.hpp`, `src/native/access_snapshot.cpp`, `src/native/android.cpp` (renames only), `tests/native/test_access_snapshot.cpp`

**Interfaces:**
- Consumes: 4e's `AndroidAccessOut`, `AndroidAccessEvent`, `buildSnapshot` and `AccessIdMap`.
- Produces:
  ```cpp
  struct SnapshotEvent { AccessEvent::Kind kind; WindowId window{}; int id = kAndroidHostViewId; std::string text; AccessLive live = AccessLive::Off; };
  struct SnapshotOptions {
      bool dropLiveAnnouncements = false;  // Android, Windows: the platform speaks live nodes itself
  };
  class SnapshotAccessOut : public AccessOut {   // not final: Windows and AT-SPI derive
  public:
      explicit SnapshotAccessOut(SnapshotOptions opts, std::function<void()> notify = {});
      void accessibilityEvents(Context&, AccessTree&, std::span<const AccessEvent>) override;
      void detach(WindowId) override;
      std::shared_ptr<const AccessSnapshot> snapshot(WindowId) const;  // any thread
      std::vector<SnapshotEvent> takeEvents();                          // any thread
      void setNotify(std::function<void()>);                            // host thread
      // Any thread: the windows with a published snapshot (AT-SPI's application children).
      std::vector<WindowId> windows() const;
  };
  using AndroidAccessEvent = SnapshotEvent;
  // Android's options: {dropLiveAnnouncements = true}.
  std::shared_ptr<SnapshotAccessOut> makeAndroidSnapshotOut(std::function<void()> notify);
  ```
  Keep `AndroidAccessOut` as `using AndroidAccessOut = SnapshotAccessOut;` so android.cpp and the 4e tests compile unchanged, apart from construction.

- [ ] **Step 1: Write the failing tests** in `test_access_snapshot.cpp`:
  - `TEST_CASE("snapshot out keeps live announcements unless told to drop them")`: a flush with a live node's Announcement (node != {}) queues it with `dropLiveAnnouncements=false`, and drops it with true. `Context::announce`'s announcement (node {}) is queued in both.
  - `TEST_CASE("snapshot out lists the windows it published")`: two windows give `windows()` of size 2. Detaching one leaves 1, and `snapshot()` of the detached one is null.
  - Every existing Android test passes unchanged, except that its construction goes through `makeAndroidSnapshotOut`.
- [ ] **Step 2: Run them to see them fail.** Run: `cmake --build build-ci-default --target widgetbox_native_tests && build-ci-default/tests/widgetbox_native_tests -sf="*test_access_snapshot.cpp"`. Expected: compile failure (no `SnapshotAccessOut`).
- [ ] **Step 3: Implement the rename and the options.** The behaviour with Android's options must be byte-identical to 4e's. `windows()` reads `published_` under the mutex.
- [ ] **Step 4: Run them to see them pass**, then build the Android job: `cmake -DJOB=android -P tools/ci/run.cmake`. Expected: PASS. android.cpp changed, so the emulator run is required. This is the only isolated-emulator command allowed.
- [ ] **Step 5: Commit** `refactor(native): SnapshotAccessOut, the platform-neutral snapshot publisher`.

### Task 2: access_text: offsets and boundaries over UTF-8

**Files:**
- Create: `src/native/access_text.hpp`, `src/native/access_text.cpp`, `tests/native/test_access_text.cpp`
- Modify: `src/native/CMakeLists.txt` (compiled everywhere)

**Interfaces:**
- Produces (namespace `wb::native::detail`):
  ```cpp
  // Code points: a byte that does not start a valid sequence counts as one (U+FFFD), as utf16Offset does.
  int codePointCount(std::string_view utf8);
  int codePointOffset(std::string_view utf8, int byteOffset);  // <0 gives -1; clamped; inside a sequence counts its start
  int byteOfCodePoint(std::string_view utf8, int cpOffset);    // <0 gives -1; past the end gives size()
  // The byte offset of the next or previous code point boundary from `byte` (clamped to [0, size]).
  int nextCharByte(std::string_view utf8, int byte);
  int prevCharByte(std::string_view utf8, int byte);
  enum class TextUnit : std::uint8_t { Character, Word, Line, Paragraph, Document };
  // The [start, end) byte range of the unit holding `byte`.
  //  - Character: one code point.
  //  - Word: a run of word bytes (ASCII alnum, '_', or any byte >= 0x80) plus the spaces after it;
  //    a run of other non-space bytes is its own word.
  //  - Line and Paragraph: up to and including the next '\n'.
  //  - Document: everything.
  // At size(), the last unit (empty text gives {0, 0}).
  struct ByteRange { int start = 0, end = 0; bool operator==(const ByteRange&) const = default; };
  ByteRange unitAt(std::string_view utf8, int byte, TextUnit unit);
  // Moves `byte` by `count` units (negative: backwards) to unit starts, clamped to [0, size].
  // Returns the units actually moved.
  int moveByUnits(std::string_view utf8, int& byte, TextUnit unit, int count);
  ```
- The UTF-16 conversions stay in `access_map` (`utf16Offset`, `utf8Offset`).

- [ ] **Step 1: Write the failing tests:**
  - `TEST_CASE("code point offsets count invalid bytes as one")`: with `s = "a\xC3\xA9\xF0\x9F\x98\x80" "b\xFF"`:
    - `codePointCount(s) == 5`;
    - `codePointOffset(s, 3) == 2`;
    - `codePointOffset(s, 4) == 2`, because byte 4 lies inside the emoji;
    - `byteOfCodePoint(s, 3) == 7`;
    - `byteOfCodePoint(s, 9) == 9`;
    - `codePointOffset(s, -1) == -1`.
  - `TEST_CASE("character steps cross whole code points")`: in that `s`, `nextCharByte(s, 1) == 3`, `nextCharByte(s, 3) == 7` and `prevCharByte(s, 7) == 3`.
  - `TEST_CASE("word, line and document units")`: in `"hello, wide world\nnext"`:
    - Word at 2 is {0, 5};
    - Word at 5 is {5, 7}, the "," run plus its space;
    - Word at 8 is {7, 12};
    - Line at 3 is {0, 18};
    - Line at 19 is {18, 22};
    - Document is {0, 22}.
  - `TEST_CASE("moving by units clamps and reports the moved count")`: from 0, moving by Word +2 lands on 7 and returns 2. Moving by Word +10 lands on the end and returns the real count. Moving by Character -1 from 0 returns 0.
  - `TEST_CASE("empty text has one empty unit")`: every unit at 0 is {0, 0}.
- [ ] **Step 2: Run** `-sf="*test_access_text.cpp"`. Expected: compile failure.
- [ ] **Step 3: Implement** with a decoder shared with `utf16Offset` (reuse access_map.cpp's code-point reader by moving it to an internal header, or call it). Make no allocation.
- [ ] **Step 4: Run.** Expected: PASS.
- [ ] **Step 5: Commit** `feat(native): text offsets and boundaries for the desktop bridges`.

### Task 3: Desktop role, state and action maps

**Files:**
- Create: `src/native/access_map_desktop.hpp`, `src/native/access_map_desktop.cpp`, `tests/native/test_access_map_desktop.cpp`
- Modify: `src/native/CMakeLists.txt`, `tests/CMakeLists.txt` (`WB_HAVE_ATSPI_CONSTANTS` when `check_include_file_cxx(at-spi-2.0/atspi/atspi-constants.h)` succeeds with `/usr/include/at-spi-2.0` on the path)

**Interfaces:**
- Produces (namespace `wb::native::detail`). The constants are defined here, because the pure file cannot include OS headers. Tasks 4, 6 and 9 `static_assert` them against the real headers where those exist.
  ```cpp
  // ---- UI Automation ----
  namespace uia { inline constexpr int kButton = 50000, kCheckBox = 50002, kComboBox = 50003, kEdit = 50004,
      kImage = 50006, kListItem = 50007, kList = 50008, kMenu = 50009, kMenuBar = 50010, kMenuItem = 50011,
      kProgressBar = 50012, kRadioButton = 50013, kSlider = 50015, kSpinner = 50016, kTab = 50018,
      kTabItem = 50019, kText = 50020, kToolBar = 50021, kToolTip = 50022, kTree = 50023, kTreeItem = 50024,
      kCustom = 50025, kGroup = 50026, kDataGrid = 50028, kDataItem = 50029, kWindow = 50032, kPane = 50033,
      kHeaderItem = 50035, kTable = 50036, kSeparator = 50038; }
  int uiaControlType(AccessRole r);
  // The LocalizedControlType text for the roles UIA has no type for, else empty:
  // Cell "cell", Splitter "splitter", Status "status", Alert "alert".
  std::string_view uiaLocalizedType(AccessRole r);
  struct UiaPatterns { bool invoke = false, toggle = false, value = false, rangeValue = false,
      expandCollapse = false, selectionItem = false, scroll = false, text = false, grid = false, gridItem = false;
      bool operator==(const UiaPatterns&) const = default; };
  UiaPatterns uiaPatterns(const AccessInfo& info);
  // UIA ToggleState: 0 off, 1 on, 2 indeterminate. ExpandCollapseState: 0 collapsed, 1 expanded, 3 leaf.
  int uiaToggleState(const AccessStates& s);
  int uiaExpandCollapseState(const AccessStates& s);
  // LiveSetting: 0 off, 1 polite, 2 assertive.
  int uiaLiveSetting(AccessLive l);

  // ---- AT-SPI ----
  // AtspiRole values, verbatim from at-spi2-core's atspi-constants.h (enum order).
  std::uint32_t atspiRole(AccessRole r);
  std::string_view atspiRoleName(AccessRole r);  // GetRoleName: "push button", "check box", ...
  // GetState: two uint32 words, a bit per AtspiStateType.
  std::array<std::uint32_t, 2> atspiStates(const AccessInfo& info, bool showing);
  // GetInterfaces: always "org.a11y.atspi.Accessible" and "org.a11y.atspi.Component"; plus Action when
  // any action maps (atspiActions), Value with a range, Text for TextField, TextArea, SpinButton,
  // Text or Status with a value or name, and EditableText with SetText. In that order.
  std::vector<std::string_view> atspiInterfaces(const AccessInfo& info);
  struct AtspiActionEntry { AccessAction action; std::string_view name; };
  // The node's actions in this order and these names: Activate "click", Focus "focus",
  // Increment "increment", Decrement "decrement", Expand "expand", Collapse "collapse",
  // ShowMenu "showmenu", ScrollForward "scroll forward", ScrollBackward "scroll backward",
  // Dismiss "dismiss". SetText and SetSelection go through EditableText and Text instead.
  std::vector<AtspiActionEntry> atspiActions(const AccessActions& a);

  // ---- macOS ----
  struct MacRole { std::string_view role, subrole; bool operator==(const MacRole&) const = default; };
  MacRole macRole(const AccessNode& n);  // n.children decides ListItem (see the table)
  ```
- **The role tables.** Every role is covered; tests pin each row.

| AccessRole | UIA | AT-SPI | macOS role / subrole |
|---|---|---|---|
| Generic | Custom | panel | AXGroup |
| Group | Group | panel | AXGroup |
| Text | Text | label | AXStaticText |
| Button | Button | push button | AXButton |
| Checkbox | CheckBox | check box | AXCheckBox |
| Radio | RadioButton | radio button | AXRadioButton |
| Slider | Slider | slider | AXSlider |
| SpinButton | Spinner | spin button | AXIncrementor |
| ProgressBar | ProgressBar | progress bar | AXProgressIndicator |
| TextField | Edit | entry (password text when `states.password`) | AXTextField (AXSecureTextField when password) |
| TextArea | Edit | text | AXTextArea |
| ComboBox | ComboBox | combo box | AXPopUpButton |
| List | List | list | AXList |
| ListItem | ListItem | list item | AXStaticText (leaf) / AXGroup (with children) |
| Tree | Tree | tree | AXOutline |
| TreeItem | TreeItem | tree item | AXRow / AXOutlineRow |
| Table | Table | table | AXTable |
| Row | DataItem | table row | AXRow / AXTableRow |
| Cell | Custom ("cell") | table cell | AXCell |
| ColumnHeader | HeaderItem | column header | AXButton / AXSortButton |
| Grid | DataGrid | table | AXList |
| TabList | Tab | page tab list | AXTabGroup |
| Tab | TabItem | page tab | AXRadioButton / AXTabButton |
| TabPanel | Pane | panel | AXGroup |
| Menu | Menu | menu | AXMenu |
| MenuBar | MenuBar | menu bar | AXMenuBar |
| MenuItem | MenuItem | menu item | AXMenuItem |
| Toolbar | ToolBar | tool bar | AXToolbar |
| Separator | Separator | separator | AXSplitter |
| Image | Image | image | AXImage |
| Dialog | Window | dialog | AXGroup / AXDialog |
| Alert | Text ("alert") | alert | AXGroup / AXApplicationAlert |
| Status | Text ("status") | status bar | AXStaticText / AXApplicationStatus |
| ScrollArea | Pane | scroll pane | AXScrollArea |
| Splitter | Pane ("splitter") | split pane | AXSplitter |
| Window | Window | frame | AXGroup |
| Tooltip | ToolTip | tool tip | AXHelpTag |

- **UIA patterns:**
  - invoke: Activate on a node that is not checkable and not selectable.
  - toggle: checkable.
  - selectionItem: selectable.
  - value: SetText, or a non-empty value without a range.
  - rangeValue: a range.
  - expandCollapse: Expand or Collapse, or expandable.
  - scroll: ScrollForward or ScrollBackward.
  - text: TextField, TextArea or SpinButton with SetText or SetSelection, or one that is readOnly with a value.
  - grid: rowCount ≥ 0 and columnCount ≥ 0.
  - gridItem: rowIndex ≥ 0.
- **AT-SPI states:**
  - enabled and sensitive unless disabled;
  - visible always; showing when the rect is non-empty (the `showing` argument);
  - focusable, focused, checkable, checked, indeterminate (from mixed), selectable, selected, expandable, expanded, collapsed (expandable and not expanded), read-only, modal;
  - editable for SetText and not readOnly;
  - multi-line, or single-line for TextField;
  - active on a Window.

- [ ] **Step 1: Write the failing tests:**
  - `TEST_CASE("every role has a UIA type, an AT-SPI role and a macOS role")`: loop over all 37 AccessRoles. Assert each table row exactly, writing the expected values in the test as a table.
  - `TEST_CASE("UIA patterns follow the actions and states")`:
    - a Checkbox with Activate gives toggle and not invoke;
    - a Slider with Increment, Decrement and a range gives rangeValue only;
    - a TextField with SetText and SetSelection gives value and text;
    - a Row with rowIndex 2 gives gridItem;
    - a List with ScrollForward gives scroll.
  - `TEST_CASE("AT-SPI states, interfaces and actions")`:
    - a disabled focused checkbox has no enabled or sensitive bits, and has the focused and checked bits;
    - a TextField with SetText gives the interfaces `Accessible, Component, Action, Text, EditableText`, with Action present because of Focus;
    - `atspiActions` of {Activate, ShowMenu, Expand} is click, expand and showmenu, in that order.
  - Under `#ifdef WB_HAVE_ATSPI_CONSTANTS`, `TEST_CASE("AT-SPI values match atspi-constants.h")`: compare every `atspiRole` and the state bit positions used with `ATSPI_ROLE_*` and `ATSPI_STATE_*`.
- [ ] **Step 2: Run** `-sf="*test_access_map_desktop.cpp"`. Expected: compile failure.
- [ ] **Step 3: Implement** with switch statements and no allocation, except the vectors returned.
- [ ] **Step 4: Run.** Expected: PASS.
- [ ] **Step 5: Commit** `feat(native): desktop accessibility role and state maps`.

### Task 4: Windows UI Automation providers

**Files:**
- Create: `src/native/access_win32.cpp`, `tests/native/test_access_win32.cpp` (`#ifdef _WIN32`), `tools/ci/mingw-w64.cmake`
- Modify: `src/native/access_source.{hpp,cpp}` (`makeWin32AccessOut`), `src/native/CMakeLists.txt` (source and links on WIN32), `tools/ci/run.cmake` (`JOB=wine`)

**Interfaces:**
- Consumes: `SnapshotAccessOut` (Task 1), the `uia*` maps (Task 3), `Shared::postAccessAction` and `postScreenReader`.
- Produces:
  - `std::shared_ptr<AccessOut> makeWin32AccessOut(std::shared_ptr<Shared>)` in `access_source.hpp`. `makeAccessSource` returns it on `_WIN32`.
  - Test hooks in `native_detail.hpp`, compiled on `_WIN32` only:
    ```cpp
    // The UIA root provider of an attached HWND (AddRef'd), as WM_GETOBJECT would return it; null when not attached.
    IRawElementProviderSimple* uiaRootForTesting(Platform& p, void* hwnd);
    // Delivers WM_GETOBJECT(UiaRootObjectId) to the subclassed window procedure.
    long long sendGetObjectForTesting(void* hwnd);
    ```
    These declarations use `void*` and a forward-declared `struct IRawElementProviderSimple;`, so no OS header is needed.
- **How it works:**
  - **attach(HWND)**, on the host thread:
    - `SetWindowSubclass(hwnd, proc, id, ptr)` with a per-window state `UiaWindow`, which holds `hwnd`, `WindowId`, `std::weak_ptr<SnapshotAccessOut>`, `std::shared_ptr<Shared>`, a mutex-guarded `alive` flag and the list of live provider objects.
    - The proc answers `WM_GETOBJECT` with `lParam == UiaRootObjectId` by calling `Shared::postScreenReader(true)` (once per activation) and returning `UiaReturnRawElementProvider(hwnd, wParam, lParam, root)`.
    - On `WM_SETTINGCHANGE` with `wParam == SPI_SETSCREENREADER`, it re-reads `SPI_GETSCREENREADER` and posts the result.
    - It defers everything else to `DefSubclassProc`.
  - **detach**: sets `alive = false`, calls `UiaDisconnectProvider` on each live provider, then `UiaReturnRawElementProvider(hwnd, 0, 0, nullptr)` and `RemoveWindowSubclass`.
  - **refresh**: when `SPI_GETSCREENREADER` is true, posts true. When it is false, it posts false unless `UiaClientsAreListening()` is true. A client that is still connected keeps a query-activated reader.
  - **Providers**: hand-written COM (`IUnknown` with a `std::atomic<ULONG>` count), with no ATL.
    - `UiaNode` implements `IRawElementProviderSimple`, `IRawElementProviderFragment` and the pattern interfaces `IInvokeProvider`, `IToggleProvider`, `IValueProvider`, `IRangeValueProvider`, `IExpandCollapseProvider`, `ISelectionItemProvider`, `IScrollProvider`, `IGridProvider` and `IGridItemProvider`.
    - `UiaRoot` adds `IRawElementProviderFragmentRoot`, for snapshot id `nodes[0].id`.
    - `ProviderOptions_ServerSideProvider`, with `UseComThreading` not set.
    - Each holds `shared_ptr<UiaWindow>` and its virtual id.
    - **Every method**:
      1. takes `out->snapshot(window)`;
      2. finds its id, or returns `UIA_E_ELEMENTNOTAVAILABLE` when `!alive` or the id is missing;
      3. answers from the node.
  - **Properties** (`GetPropertyValue`):
    - Name: `info.name`.
    - ControlType: `uiaControlType`. LocalizedControlType: when `uiaLocalizedType` is non-empty.
    - HelpText: `description`.
    - IsEnabled, HasKeyboardFocus, IsKeyboardFocusable, IsPassword, IsOffscreen (the rect is empty).
    - IsDialog: a Dialog.
    - LiveSetting: `uiaLiveSetting(info.live)`.
    - AutomationId: `"wb-" + id`.
    - ProviderDescription: `"WidgetBox"`.
    - FrameworkId: `"WidgetBox"`.
  - **Navigation**: Parent, NextSibling, PreviousSibling, FirstChild and LastChild from the snapshot. The root's parent is null, since the host HWND provider supplies it through `get_HostRawElementProvider` → `UiaHostProviderFromHwnd`.
  - **Runtime id** `{UiaAppendRuntimeId, id}`.
  - **Bounding rectangle**: `rectPx` → `ClientToScreen(hwnd)`, as doubles.
  - **`ElementProviderFromPoint`**: `ScreenToClient`, then `snapshot.hitTest`.
  - **`GetFocus`**: `snapshot.focus`.
  - **`SetFocus`**: posts Focus.
  - **Patterns**: `GetPatternProvider` returns the node itself QI'd when `uiaPatterns` says so, else null.
  - **Actions**: Invoke, Toggle and Select post Activate. Expand and Collapse post themselves.
    - `IValueProvider::SetValue` posts SetText with the UTF-8 of the BSTR, through `utf8Of`.
    - `IRangeValueProvider::SetValue(v)` posts one Increment when `v > now` and one Decrement when `v < now`. A ruling: there is no SetValue action. SmallChange is `step`. IsReadOnly means no Increment and no Decrement.
    - `IScrollProvider::Scroll` posts ScrollForward for an increment of either kind and ScrollBackward for a decrement. Percentages and view sizes are `UIA_ScrollPatternNoScroll`, and HorizontallyScrollable is false.
    - `IGridProvider::GetItem` searches the snapshot for the child with that row and column, or returns `E_INVALIDARG`.
  - **Events** (the `SnapshotAccessOut` notify hook, on the host thread inside the flush, only when `UiaClientsAreListening()`):
    - FocusChanged → `UiaRaiseAutomationEvent(node, UIA_AutomationFocusChangedEventId)`.
    - TreeChanged → `UiaRaiseStructureChangedEvent(node or root, StructureChangeType_ChildrenInvalidated, runtimeId)`.
    - NodeChanged → a Name property change. ValueChanged → `UIA_ValueValuePropertyId` or `UIA_RangeValueValuePropertyId`.
    - A live node's change → `UIA_LiveRegionChangedEventId`.
    - Announcement with node {} → `UiaRaiseNotificationEvent` (from `GetProcAddress(uiautomationcore, ...)`; skipped when missing), with `NotificationKind_Other`, `NotificationProcessing_ImportantMostRecent` for assertive and `CurrentThenMostRecent` for polite.
    - ScreenChanged → a StructureChanged on the root.
    - Options: `{dropLiveAnnouncements = true}`, because Narrator speaks live regions itself.
  - **Ruling:** ShowMenu and Dismiss have no UIA pattern, so they are reached by the keyboard. Recorded for Task 11's table.
- **`JOB=wine`** (run.cmake):
  - Configure with `-DCMAKE_TOOLCHAIN_FILE=tools/ci/mingw-w64.cmake -DWIDGETBOX_BACKEND_SDL3=OFF -DWIDGETBOX_BACKEND_VULKAN=OFF -DWIDGETBOX_BUILD_EXAMPLES=OFF -DWIDGETBOX_CODE=OFF -DWIDGETBOX_INSTALL=OFF`.
  - Build `widgetbox_native_tests`.
  - Run it with `WINEPREFIX=<build>/wineprefix WINEDEBUG=-all wine widgetbox_native_tests.exe`.
  - The toolchain file sets `x86_64-w64-mingw32-{gcc,g++,windres}`, `CMAKE_SYSTEM_NAME Windows` and the root path.
  - If the text module will not cross-build, set `-DWIDGETBOX_TEXT=OFF` and record a ruling.

- [ ] **Step 1: Write the failing tests** in `test_access_win32.cpp`. Use a real hidden HWND (`RegisterClassW` with `DefWindowProcW`) and a Context window. Attach through `PlatformAccess` so the Platform's Win32 source is the one under test. Each test runs `ctx.update()` and `platform.poll()` as a host loop would.
  - `TEST_CASE("UIA: no tree until a client asks for the root")`:
    - after attach and update, `ctx.accessibilityTree()` is null;
    - after `sendGetObjectForTesting(hwnd)`, poll and update, it is non-null;
    - after a second update, the root has the Button "OK" as a child.
  - `TEST_CASE("UIA: names, control types and patterns of a dialog")`:
    - the root's first child has `UIA_NamePropertyId == L"OK"` and ControlType 50000, and `GetPatternProvider(UIA_InvokePatternId)` is non-null;
    - `Invoke()` then poll and update fires the button's `onClick` once;
    - a Checkbox's toggle state is 0, and 1 after Toggle;
    - a Slider's `IRangeValueProvider` Value is its value, and `SetValue(now+1)` moves one step.
  - `TEST_CASE("UIA: bounding rectangles are screen pixels at scale")`: with dpiScale 2 and userScale 1.25, a node at layout {10, 20, 40, 8} has rectangle `{left + 25, top + 50, 100, 20}`, where left and top come from `ClientToScreen` of (0, 0).
  - `TEST_CASE("UIA: an element of a removed node is not available")`: hold the button's provider, remove the button, then update. `get_BoundingRectangle` returns `UIA_E_ELEMENTNOTAVAILABLE` and `Invoke` posts nothing.
  - `TEST_CASE("UIA: detach while a client holds an element")`: hold a provider, call `platform.detach(window)`, and every call returns `UIA_E_ELEMENTNOTAVAILABLE`. `Release` to zero does not crash.
  - `TEST_CASE("UIA constants match the SDK")`: `static_assert(uia::kButton == UIA_ButtonControlTypeId)` and so on for every constant.
- [ ] **Step 2: Run them with the wine job and see them fail.** Run: `cmake -DJOB=wine -P tools/ci/run.cmake`. Expected: compile failure.
- [ ] **Step 3: Implement** `access_win32.cpp` and the job. Link `uiautomationcore ole32 oleaut32 comctl32` on WIN32.
- [ ] **Step 4: Run.**
  - `cmake -DJOB=wine -P tools/ci/run.cmake`: PASS. If Wine's uiautomationcore lacks a function that a test needs, that test checks `wine_get_version` (`GetProcAddress(GetModuleHandleW(L"ntdll"), "wine_get_version")`), skips with `MESSAGE`, and records a ruling. It still runs on CI.
  - `cmake -DJOB=default -P tools/ci/run.cmake`: PASS. On Linux nothing new builds except the pure files.
- [ ] **Step 5: Commit** `feat(native): Windows UI Automation bridge`.

### Task 5: Windows TextPattern and the UIA client test

**Files:**
- Modify: `src/native/access_win32.cpp`, `tests/native/test_access_win32.cpp`

**Interfaces:**
- Consumes: `access_text` (Task 2) and the Task 4 providers.
- Produces:
  - `UiaTextRange : ITextRangeProvider`, holding `shared_ptr<UiaWindow>`, the node's id and `[start, end)` UTF-8 byte offsets into the value it was made from. It is re-clamped to the current value's size on each call.
  - `UiaNode` implements `ITextProvider` when `uiaPatterns(info).text`:
    - `get_DocumentRange` → {0, size};
    - `GetSelection` → one range from `info.selectionStart`/`selectionEnd` (bytes), or a degenerate range at the end when -1;
    - `GetVisibleRanges` → the document range;
    - `RangeFromChild`/`RangeFromPoint` → the document range;
    - `get_SupportedTextSelection` → `SupportedTextSelection_Single`.
- **Text unit mapping:** UIA's Character, Format, Word, Line, Paragraph, Page and Document map to TextUnit Character, Character, Word, Line, Paragraph, Document and Document.
- **The range methods:**
  - `Clone`; `Compare`; `CompareEndpoints`;
  - `ExpandToEnclosingUnit` (`unitAt`); `Move` and `MoveEndpointByUnit` (`moveByUnits`); `MoveEndpointByRange`;
  - `GetText(maxLength)`: UTF-16 of the bytes, truncated to `maxLength` UTF-16 units when ≥ 0;
  - `Select` posts SetSelection with these byte offsets;
  - `GetBoundingRectangles`: the node's rect, one rectangle, because there are no per-character rects (documented);
  - `GetEnclosingElement`: the node;
  - `FindAttribute`, `FindText` and `GetAttributeValue`: `UiaGetReservedNotSupportedValue` or null;
  - `ScrollIntoView`: S_OK, nothing;
  - `AddToSelection` and `RemoveFromSelection`: `E_NOTIMPL`;
  - `GetChildren`: an empty SAFEARRAY.
- **Events:** a ValueChanged on a text node also raises `UIA_Text_TextChangedEventId`. A NodeChanged whose selection moved raises `UIA_Text_TextSelectionChangedEventId`. The snapshot keeps the previous selection per node id for this comparison, on the host thread.

- [ ] **Step 1: Write the failing tests:**
  - `TEST_CASE("UIA text: document, selection and units over non-ASCII")`: in a TextField with value "aé😀b wide" and its caret at byte 7, after the emoji:
    - `GetSelection` gives a degenerate range whose `GetText(-1)` is empty;
    - expanding it to Character gives `L"b"`;
    - expanding to Word gives `L"aé😀b "`, because bytes ≥ 0x80 are word bytes (Task 2);
    - `DocumentRange.GetText(-1) == L"aé😀b wide"`;
    - `Move(Character, -1)` from byte 7 lands on the emoji. After `ExpandToEnclosingUnit(Character)`, `GetText` gives the surrogate pair.
  - `TEST_CASE("UIA text: Select posts a SetSelection in bytes")`: selecting the range found for "wide" runs the field's selection to bytes {9, 13}.
  - `TEST_CASE("UIA client: Narrator's view of a dialog")`, not under Wine (skip with MESSAGE):
    1. A second thread calls `CoInitializeEx(MTA)`, creates `CUIAutomation`, calls `ElementFromHandle(hwnd)`, and finds the first child by `UIA_NamePropertyId == "OK"`.
    2. It checks `CurrentControlType == UIA_ButtonControlTypeId` and calls `IUIAutomationInvokePattern::Invoke`.
    3. Meanwhile the main thread pumps messages, polls and updates, counted up to 600 iterations of `MsgWaitForMultipleObjects(…, 50 ms)`, until the button's `onClick` count is 1 or the client thread reports failure.
    4. Pass condition: the client thread reports success, and the click count is 1.
- [ ] **Step 2: Run** with `JOB=wine`. Expected: FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** with `JOB=wine`. Expected: PASS, with the client test skipped under Wine.
- [ ] **Step 5: Commit** `feat(native): UI Automation text pattern and an in-process client test`.

### Task 6: macOS NSAccessibility bridge

**Files:**
- Create: `src/native/access_mac.mm`, `tests/native/test_access_mac.mm`
- Modify: `src/native/access_source.{hpp,cpp}` (`makeMacAccessOut`), `src/native/CMakeLists.txt` (macOS, not iOS: `access_mac.mm`, `WB_NATIVE_MAC_ACCESS=1`, `-fobjc-arc`), `tests/CMakeLists.txt` (adds `native/*.mm` to `widgetbox_native_tests` on macOS)

**Interfaces:**
- Consumes: `macRole` (Task 3), `iosValueText` (4e, reused for the value text), `iosActivateAction` (4e, reused for press), the Context's tree, and `Shared`.
- Produces:
  - `std::shared_ptr<AccessOut> makeMacAccessOut(std::shared_ptr<Shared>)`. `makeAccessSource` returns it on macOS.
  - The test hook `AccessElementsProbe accessElementsForTesting(void* view, std::string_view label)` gets a macOS implementation, the same contract as iOS: `accessibilityChildren` read back from the view.
- **How it works**, everything on the main thread (host thread):
  - **attach(NSView)** sets the view's `accessibilityChildren` to the window root's child elements. It also installs a getter shim on SDL's view class, which marks the reader active on the first query:
    - **Ruling:** use an associated-object flag and `method_setImplementation` on that one view's class, wrapping `accessibilityChildren` to call `Shared::postScreenReader(true)` once, then the original.
    - A host's own view class is wrapped the same way. The wrap is undone at detach when no attached view uses the class.
  - **Elements:**
    - `WBMacAccessElement : NSAccessibilityElement`, created per node id and cached per window in an `NSMutableDictionary` keyed by `AccessNodeId`. Each holds a weak owner, the window id and its node id.
    - **Getters** read `ctx.accessibilityTree()->node(id)` live:
      - role and subrole: `macRole`;
      - label: `name`; help: `description`; value: `iosValueText`, or `@(checked)` for checkables;
      - minValue and maxValue from the range;
      - children; parent (the view for a window root's child);
      - enabled; focused (the tree's focus);
      - selected; expanded;
      - frame: `NSAccessibilityFrameInParentSpace`, converting the layout rect × userScale (points) through `convertRect:toView:nil` then `convertRectToScreen:`, with flipped y handled by the view's `isFlipped`.
    - **Actions:**
      - `accessibilityPerformPress` → `iosActivateAction`;
      - `accessibilityPerformIncrement` and `accessibilityPerformDecrement`;
      - `accessibilityPerformShowMenu` → ShowMenu;
      - `accessibilityPerformCancel` → Dismiss;
      - `setAccessibilityFocused:YES` → Focus;
      - `setAccessibilityExpanded:` → Expand or Collapse;
      - `setAccessibilityValue:` on text → SetText.
      - `isAccessibilitySelectorAllowed:` follows the node's actions.
      - Each calls `ctx.requestAccessibilityAction` directly, since it runs on the host thread, and returns its result.
    - **A missing node** gives nil getters, NO actions and an empty frame. Its element stays until the next rebuild drops it.
  - **Flush:** a TreeChanged rebuilds the cached children arrays of the window, and the view's `accessibilityChildren`.
  - **Notifications** with `NSAccessibilityPostNotification`:
    - FocusChanged → `NSAccessibilityFocusedUIElementChangedNotification` on the new element;
    - TreeChanged → `NSAccessibilityLayoutChangedNotification` on the view;
    - ValueChanged → `NSAccessibilityValueChangedNotification`;
    - NodeChanged → `NSAccessibilityTitleChangedNotification`;
    - ScreenChanged → LayoutChanged with `NSAccessibilityUIElementsKey`;
    - Announcement → `NSAccessibilityAnnouncementRequestedNotification` posted on `NSApp` with `{NSAccessibilityAnnouncementKey: text, NSAccessibilityPriorityKey: assertive ? NSAccessibilityPriorityHigh : NSAccessibilityPriorityMedium}`. Live nodes keep their announcements, because macOS has no live regions.
  - **Reader flag:** KVO on `NSWorkspace.sharedWorkspace` key `voiceOverEnabled` (10.13+) posts its value. Its initial value is posted at construction.
  - **The Context pointer:** the element owner is an ObjC object holding a C++ pointer to an `AccessMacState`, with `Context*`, the window map and `alive`. Detach and destruction set `alive = NO`, clear the view's children, and remove the KVO observer.

- [ ] **Step 1: Write the failing tests** in `test_access_mac.mm`. Use `[NSApplication sharedApplication]` and a real borderless `NSWindow` (not shown) with a content view, attached through the Platform. Each test runs poll and update.
  - `TEST_CASE("macOS: no tree until the view's children are asked for")`: the tree is null after attach and update. After `[view accessibilityChildren]`, poll and update, it is non-null, and the next `accessibilityChildren` holds an element with role `AXButton` and label `@"OK"`.
  - `TEST_CASE("macOS: press, increment and values")`: `accessibilityPerformPress` on OK returns YES, and the click fires once at the next update, where queued actions run. After two `accessibilityPerformIncrement` calls and an update, a slider's `accessibilityValue` is two steps higher.
  - `TEST_CASE("macOS: frames are screen points")`: with userScale 1.25, a node at layout {10, 20, 40, 8} has an `accessibilityFrame` of size {50, 10}, at the window's screen origin offset by {12.5, …}. Account for the flipped y in the test's expectation, computed with the same AppKit conversions.
  - `TEST_CASE("macOS: an element of a removed node answers nil")` and `TEST_CASE("macOS: detach clears the view's children")`.
- [ ] **Step 2: You cannot run these locally.** Read every AppKit name against the 10.15+ SDK documentation. Static-assert `OBJCXX_STANDARD 26` in the .mm, as the other .mm files do.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run what you can locally:** `cmake -DJOB=default -P tools/ci/run.cmake` must stay green. The macOS build and test run on CI (see Execution note).
- [ ] **Step 5: Commit** `feat(native): macOS NSAccessibility bridge`.

### Task 7: macOS text attributes

**Files:**
- Modify: `src/native/access_mac.mm`, `tests/native/test_access_mac.mm`

**Interfaces:**
- Consumes: `access_text` (Task 2), and `utf16Offset` and `utf8Offset` (4e).
- Produces, on elements of TextField, TextArea and SpinButton (all ranges in UTF-16):
  - `accessibilityNumberOfCharacters`: `utf16Of(value).size()`, without allocating, by `utf16Offset(value, size)`;
  - `accessibilitySelectedTextRange` and `accessibilitySelectedText`;
  - `accessibilityInsertionPointLineNumber`; `accessibilityVisibleCharacterRange` (all);
  - `accessibilityStringForRange:`, `accessibilityLineForIndex:` and `accessibilityRangeForLine:` (Line units);
  - `accessibilityFrameForRange:`: the element's frame, documented;
  - `setAccessibilitySelectedTextRange:` → SetSelection in bytes;
  - `setAccessibilityValue:` → SetText.
  - A ValueChanged on a text node also posts `NSAccessibilitySelectedTextChangedNotification` when the selection moved. The previous selection is kept per node id.

- [ ] **Step 1: Write the failing tests:** `TEST_CASE("macOS text: ranges are UTF-16 over non-ASCII")`. With the value "aé😀b" and the caret at byte 7:
  - `accessibilitySelectedTextRange` is {4, 0};
  - `accessibilityNumberOfCharacters` is 5;
  - `accessibilityStringForRange:{2, 2}` is the emoji;
  - setting the range {1, 1} selects bytes {1, 3}.
- [ ] **Step 2: Check by reading**, as Task 6 does.
- [ ] **Step 3: Implement.**
- [ ] **Step 4:** the default job stays green. CI runs the macOS test.
- [ ] **Step 5: Commit** `feat(native): macOS accessibility text attributes`.

### Task 8: The runtime libdbus loader

**Files:**
- Create: `src/native/dbus_loader.hpp`, `src/native/dbus_loader.cpp`, `tests/native/test_dbus_loader.cpp`
- Modify:
  - `src/native/CMakeLists.txt`: on Linux, not Android, the source plus `${CMAKE_DL_LIBS}`.
  - `tests/CMakeLists.txt`: when `dbus-run-session` is found, `add_test(NAME widgetbox_native_dbus COMMAND ${CMAKE_COMMAND} -E env WB_DBUS_TEST_SESSION=1 dbus-run-session -- $<TARGET_FILE:widgetbox_native_tests> -ts=dbus)`.
  - `tests/native/test_main.cpp`: unless `WB_DBUS_TEST_SESSION=1`, it unsets `DBUS_SESSION_BUS_ADDRESS` and `AT_SPI_BUS_ADDRESS` before any test runs. So no native test, and no Platform a test constructs, ever reaches the developer's real session or accessibility bus, where Orca may run. The `dbus` suite skips with MESSAGE when the variables are unset.
  - `tests/native/dbus-test-session.conf`: a minimal session bus config for `dbus-run-session --config-file`, with a unix listen in a temporary directory, EXTERNAL auth, an allow-all policy, and no `<servicedir>`. The private bus can then auto-start no system service, such as `at-spi-bus-launcher`, which would read the user's settings. The add_test command passes it.
  - `tools/ci/run.cmake`: `_ctest_unset` also unsets `DBUS_SESSION_BUS_ADDRESS` and `AT_SPI_BUS_ADDRESS` on Linux, for the sdl3 tests and the example smokes, whose `wb::App` would otherwise register on the real bus.

**Interfaces:**
- Produces (namespace `wb::native::detail::dbus`; no libdbus header; opaque types are `struct DBusConnection; struct DBusMessage;`):
  ```cpp
  // The libdbus-1.so.3 functions used, resolved with dlopen/dlsym once. Null when the library or any
  // symbol is missing (then there is no D-Bus anywhere).
  struct Api;  // the function pointers: connection open_private/close/unref/get_unix_fd/read_write/
               // pop_message/send/send_with_reply_and_block/flush, bus_register/get_unique_name/add_match/
               // request_name, message new_method_call/new_method_return/new_error/new_signal/unref/
               // get_type/get_path/get_interface/get_member/get_sender/get_signature/get_serial/
               // set_no_reply, the iter functions (init, init_append, next, get_arg_type,
               // get_element_type, get_basic, recurse, append_basic, open_container, close_container),
               // error_init/free/is_set, threads_init_default.
  const Api* api();
  // A DBusMessageIter is 72 bytes on every supported ABI (libdbus's public struct, 14 pointer-or-int
  // fields); Iter wraps a 16-pointer aligned buffer so no header is needed. static_assert in the test
  // against <dbus/dbus.h> when it is found (WB_HAVE_DBUS_H).
  class Reader { /* readU32/readI32/readBool/readDouble/readString/readObjectPath/enterStruct/
                    enterArray/enterVariant/leave, atEnd, type */ };
  class Writer { /* u32/i32/bool/dbl/str/path/beginStruct/beginArray(sig)/beginDict/beginVariant(sig)/end */ };
  struct Connection {  // RAII over a private connection: close + unref
      static std::unique_ptr<Connection> open(std::string_view address);  // registers with the bus
      int fd() const; std::string_view uniqueName() const;
      DBusMessage* raw() const;  // ...
  };
  // The session bus address (DBUS_SESSION_BUS_ADDRESS), empty when unset.
  std::string sessionAddress();
  ```
  The helper set must cover every signature used by Tasks 9 and 10:
  - `s`, `u`, `i`, `b`, `d` and `o`;
  - `(so)` and `a(so)`;
  - `au`, `as` and `a{ss}`;
  - `(iiii)`, `(sii)` and `(ii)`;
  - `a(sss)` and `a(ua(so))`;
  - variants of `s`, `d`, `i` and `(so)`.

- [ ] **Step 1: Write the failing tests** (suite `dbus`; each skips with MESSAGE when `api()` is null or `sessionAddress()` is empty):
  - `TEST_CASE("dbus: two private connections exchange a method call")`:
    1. A server connection gets its unique name.
    2. A client calls `org.example.Test.Echo` with every basic type plus `(so)`, `a{ss}` and a variant `d`, through `send_with_reply_and_block` on a thread.
    3. The server pops the call from its fd loop, reads it with `Reader`, and replies with a `Writer` echo.
    4. The client reads the same values back.
  - `TEST_CASE("dbus: a signal reaches a matching client")`: `add_match("type='signal',interface='org.example.Test'")` on the client, then the server emits a signal, and the client pops it.
  - `TEST_CASE("dbus: the iterator size matches the header")`, under `WB_HAVE_DBUS_H`.
- [ ] **Step 2: Run** `ctest --test-dir build-ci-default -R widgetbox_native_dbus --output-on-failure`. Expected: FAIL.
- [ ] **Step 3: Implement.** `dlopen("libdbus-1.so.3", RTLD_NOW | RTLD_LOCAL)`, and keep the handle until exit. Each `Connection` is used by one thread at a time.
- [ ] **Step 4: Run the dbus test, then the tsan job.** Run: `cmake -DJOB=tsan -P tools/ci/run.cmake`. Expected: PASS with no TSan report.
- [ ] **Step 5: Commit** `feat(native): runtime-loaded libdbus for AT-SPI`.

### Task 9: The AT-SPI bridge

**Files:**
- Create: `src/native/access_atspi.hpp`, `src/native/access_atspi.cpp`, `tests/native/test_access_atspi.cpp` (suite `dbus`)
- Modify: `src/native/access_source.{hpp,cpp}` (`makeAtspiAccessOut` on Linux, not Android), `src/native/CMakeLists.txt`

**Interfaces:**
- Consumes: `dbus` (Task 8), `SnapshotAccessOut` (Task 1), the `atspi*` maps (Task 3), and `Shared`.
- Produces:
  - `std::shared_ptr<AccessOut> makeAtspiAccessOut(std::shared_ptr<Shared>)`.
  - Test hooks:
    ```cpp
    // The bridge's unique name on the a11y bus, empty until registered (any thread).
    std::string atspiBusNameForTesting(Platform& p);
    // The object path of a node, or "" (host thread, after a flush).
    std::string atspiPathForTesting(Platform& p, WindowId w, AccessNodeId id);
    ```
- **How it works:**
  - **One thread per Platform,** started in the constructor when `api()` is non-null and either `AT_SPI_BUS_ADDRESS` or a session bus is set. Otherwise there is no thread and no reader.
  - **The thread:**
    1. Connects to the session bus, when present.
    2. Reads `org.a11y.Status` `IsEnabled` and `ScreenReaderEnabled` with `Properties.GetAll` on `org.a11y.Bus` `/org/a11y/bus`, and adds a match for its `PropertiesChanged`.
    3. While `IsEnabled || ScreenReaderEnabled`, or whenever `AT_SPI_BUS_ADDRESS` is set, it connects to the a11y bus (`AT_SPI_BUS_ADDRESS`, else `org.a11y.Bus.GetAddress`).
    4. It calls `org.a11y.atspi.Socket.Embed` on `org.a11y.atspi.Registry` `/org/a11y/atspi/accessible/root` with `(so)` = (its unique name, `/org/a11y/atspi/accessible/root`). A failure (no registry) is ignored, and the parent becomes `("", "/org/a11y/atspi/null")`.
    5. It posts `ScreenReaderEnabled` through `Shared::postScreenReader`.
    6. It then blocks in `poll()` on the connection fds and an `eventfd`, with no timeout.
  - **Shutdown:** writes the eventfd, the thread unembeds (`Socket.Unembed`, best effort), closes, and is joined.
  - **Objects:**
    - The application is `/org/a11y/atspi/accessible/root`, with role `application`, name taken from the first window's root name, and children the windows' roots.
    - Window `w`'s node with virtual id `v` is `/org/widgetbox/a11y/<w>/<v>`, where `w` is the WindowId's integer value and the virtual ids come from the snapshot's `AccessIdMap`.
    - A reference is `(so)`: (our unique name, path).
    - Any method call on a path other than the application marks the reader query-active once (`postScreenReader(true)`).
  - **Interfaces answered** from `snapshot(w)`; an unknown path gives `org.freedesktop.DBus.Error.UnknownObject`:
    - **Accessible:** GetChildAtIndex, GetChildren, GetIndexInParent, GetRelationSet (empty), GetRole, GetRoleName, GetLocalizedRoleName (= GetRoleName), GetState (with `showing` = the rect is non-empty), GetAttributes (`toolkit: WidgetBox`, plus `live: polite|assertive` for live nodes), GetApplication and GetInterfaces. Properties: Name, Description, Parent, ChildCount, Locale `""` and AccessibleId `"wb-<v>"`.
    - **Application** (the root only): properties ToolkitName `WidgetBox`, Version `"4f"`, AtspiVersion `"2.1"` and Id; GetLocale.
    - **Component:**
      - GetExtents(coordType): `rectPx`, where window and screen coordinates are the same. **Ruling:** the window's screen origin is not known without X11 calls, and Wayland has none. Documented.
      - Contains, GetAccessibleAtPoint (`hitTest`), GetPosition, GetSize, GetLayer (`WIDGET` 3), GetMDIZOrder (0), GetAlpha (1.0), and GrabFocus (posts Focus, returns true when the node lists Focus).
    - **Action:** GetNActions, GetName, GetLocalizedName, GetDescription (""), GetKeyBinding (""), GetActions, and DoAction (posts the action, true).
    - **Value:** properties MinimumValue, MaximumValue, CurrentValue, MinimumIncrement and Text (`iosValueText`), all through `floatSafeRange`. Setting CurrentValue posts one Increment or Decrement toward it, as the UIA ruling does.
  - **Signals** come from the notify hook on the host thread. Each is queued for the thread, which emits it after its eventfd wake:
    - FocusChanged → `org.a11y.atspi.Event.Object` `StateChanged` with detail `"focused"`, 1 on the new node and 0 on the old. If the focused window changed, `Event.Window` `Activate` on its root comes first.
    - TreeChanged → `ChildrenChanged` with detail `"add"`, on the node (or the application for a new root), index -1, and the variant child `(so)`.
    - NodeChanged → `PropertyChange` `"accessible-name"` with a variant `s`.
    - ValueChanged → `PropertyChange` `"accessible-value"`. A checkable node's checked change instead gives `StateChanged` `"checked"`.
    - Announcement → `Event.Object` `Announcement` with the text and the politeness, 1 polite or 2 assertive. Options: `{dropLiveAnnouncements = false}`.
    - ScreenChanged → `StateChanged` `"modal"` on the root.

- [ ] **Step 1: Write the failing tests** (suite `dbus`; each sets `AT_SPI_BUS_ADDRESS` to the session address with `setenv`, so the test session's bus is the a11y bus):
  - `TEST_CASE("AT-SPI: a client walks the dialog")`:
    1. A Platform is attached to a Context window holding the Button "OK", a Checkbox and a Slider, with the reader forced on (`forceScreenReaderForTesting`). Poll and update.
    2. A client connection calls `GetChildren` on the application of `atspiBusNameForTesting`, then `GetChildren` on the window root.
    3. It finds "OK" with `GetRole == atspiRole(Button)` and `GetState` holding the enabled bit.
    4. It calls `Action.DoAction(0)`.
    5. The main loop polls and updates, up to 600 counted iterations of a 50 ms `poll()` on nothing, until `onClick` has fired once.
  - `TEST_CASE("AT-SPI: no reader, no tree")`: without `AT_SPI_BUS_ADDRESS`, a session bus without `org.a11y.Bus`, and no force, gives a null tree after 10 updates.
  - `TEST_CASE("AT-SPI: the first client call activates the reader")`: with `AT_SPI_BUS_ADDRESS` set and no force, a client `GetChildren` on the window root path (from the application's children) is followed by a non-null tree after poll and update, and then by a `ChildrenChanged` signal the client receives through its match.
  - `TEST_CASE("AT-SPI: extents at scale")`: with dpiScale 2 and userScale 1.25, a node at layout {10, 20, 40, 8} gives `GetExtents(1) == (25, 50, 100, 20)`.
  - `TEST_CASE("AT-SPI: a removed node's path is an unknown object")` and `TEST_CASE("AT-SPI: destroying the Platform mid-call")`. In the second, the client's pending call either gets an answer or an error. It never hangs, using a 5 s `send_with_reply_and_block` timeout as the only wall-clock bound, which is allowed because it bounds failure, not success. The Platform's destructor returns.
  - `TEST_CASE("AT-SPI: focus and announcements are signals")`: moving the focus sends `StateChanged` `focused` 1. `ctx.announce("Saved")` sends `Announcement` `"Saved"`.
- [ ] **Step 2: Run** `ctest --test-dir build-ci-default -R widgetbox_native_dbus`. Expected: FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run it, then the default and tsan jobs.** Expected: PASS, with `runtime error` and `WARNING: ThreadSanitizer` counts of 0.
- [ ] **Step 5: Commit** `feat(native): Linux AT-SPI bridge over runtime-loaded D-Bus`.

### Task 10: AT-SPI Text and EditableText

**Files:**
- Modify: `src/native/access_atspi.cpp`, `tests/native/test_access_atspi.cpp`

**Interfaces:**
- Consumes: `access_text` (Task 2) and Task 9's dispatch.
- Produces, on nodes whose `atspiInterfaces` lists them; offsets are code points (`codePointOffset`, `byteOfCodePoint`):
  - **Text:**
    - CharacterCount and CaretOffset (`selectionEnd`, or -1);
    - GetText(start, end), where end -1 means to the end;
    - GetCharacterAtOffset;
    - GetStringAtOffset(offset, granularity), where granularity 0 is char, 1 word, 2 sentence (handled as a line), 3 line and 4 paragraph;
    - GetTextAtOffset, GetTextBeforeOffset and GetTextAfterOffset (boundary types 0 char, 1 and 2 word start and end, 5 and 6 line start and end, 3 and 4 sentence as a line), via `unitAt` and `moveByUnits`;
    - GetNSelections (1 when start != end), GetSelection(0);
    - SetSelection(0, s, e) and AddSelection → SetSelection; RemoveSelection → collapse the selection to the caret;
    - SetCaretOffset → SetSelection(o, o);
    - GetCharacterExtents and GetRangeExtents → the node's extents;
    - GetOffsetAtPoint → -1;
    - GetAttributes, GetAttributeRun and GetDefaultAttributes → an empty `a{ss}` with the offsets.
  - **EditableText:** SetTextContents → SetText. InsertText(pos, text, len) and DeleteText(s, e) → SetText of the edited value. CopyText, CutText and PasteText → false, documented.
  - **Signals:** a text node's ValueChanged also sends `TextChanged` (`"insert"` or `"delete"` with the changed span, found as the common prefix and suffix of the previous and new value, kept per node). A selection move sends `TextCaretMoved` with the caret's code-point offset, and `TextSelectionChanged` when the selection is non-empty.

- [ ] **Step 1: Write the failing tests:**
  - `TEST_CASE("AT-SPI text: offsets are code points")`: in a TextField with "aé😀b wide" and the caret at byte 7:
    - CaretOffset is 3;
    - `GetText(0, -1)` is the whole value;
    - `GetStringAtOffset(3, 1)` is `("aé😀b ", 0, 5)`, because bytes ≥ 0x80 are word bytes;
    - `GetCharacterAtOffset(2)` is 0x1F600;
    - `SetCaretOffset(1)` selects bytes {1, 1}.
  - `TEST_CASE("AT-SPI editable text")`: `InsertText(1, "X", 1)` sets the value to "aXé😀b wide". `SetTextContents("new")` sets "new".
  - `TEST_CASE("AT-SPI text signals")`: typing "c" at the end sends `TextChanged` `insert` with offset = the old length and text "c", then `TextCaretMoved`.
- [ ] **Step 2: Run.** Expected: FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run it, then the tsan job.** Expected: PASS.
- [ ] **Step 5: Commit** `feat(native): AT-SPI text and editable text`.

### Task 11: CI wiring, the guide and the manual checklists

**Files:**
- Modify:
  - `.github/workflows/ci.yml`: add `dbus` (the `dbus-run-session` provider) to the apt installs of every Linux job that runs tests.
  - `tools/ci/run.cmake`: the `wine` job in the unknown-JOB message, plus its header comment.
  - `docs/guides/accessibility.md`.
  - `include/widgetbox/native.hpp`: the comments on what each platform reports.
  - `docs/superpowers/notes/2026-10-21-layer1a-followups.md`: a 4f section with its rulings and follow-ups.
  - `README.md`: the accessibility line now names all five platforms.

**Interfaces:**
- Consumes: everything above.
- Produces: docs only, plus CI configuration.

- [ ] **Step 1: The guide** gets:
  - A "Desktop" section with how each bridge connects:
    - Windows: the `WM_GETOBJECT` subclass. An embedded host's own window procedure must pass `WM_GETOBJECT` through to the subclass chain, so it must not answer it itself.
    - macOS: elements on the attached `NSView`.
    - Linux: AT-SPI over the a11y bus, with libdbus loaded at runtime.
  - When a reader counts as active on each platform, and what the first query costs.
  - The three role tables from Task 3.
  - The unmapped cases:
    - UIA ShowMenu and Dismiss;
    - RangeValue and AT-SPI CurrentValue moving one step;
    - no per-character rects;
    - AT-SPI screen coordinates equal to window coordinates;
    - Copy, Cut and Paste in EditableText;
    - word boundaries that are byte-class runs, not Unicode word segmentation.
  - Manual per-release checklists for Narrator, NVDA, VoiceOver on macOS and Orca. Each covers: navigate the dialog, activate a button, toggle a checkbox, adjust a slider, read and edit a text field with the caret by character and word, a list's rows, a toast spoken once, and closing a dialog while focused inside it.
- [ ] **Step 2: CI.** The workflow's Linux jobs install `dbus`. `tests/CMakeLists.txt` from Task 8 already adds `widgetbox_native_dbus` when `dbus-run-session` is found. On Linux CI, make it a hard requirement: `if(DEFINED ENV{CI} AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT DBUS_RUN_SESSION) message(FATAL_ERROR ...)`, so a missing package fails the job instead of skipping the AT-SPI tests.
- [ ] **Step 3: Verify locally.** Run `cmake -DJOB=default`, `tsan`, `libcxx`, `nocode` and `wine` with `-P tools/ci/run.cmake`. All must exit 0, with the `runtime error` and ThreadSanitizer counts at 0.
- [ ] **Step 4: Commit** `docs: desktop accessibility guide, mappings and manual checklists`, plus `ci: dbus for the AT-SPI test [skip ci]` if separate.

---

## Execution note: macOS and Windows on CI

Nothing that runs locally compiles `access_mac.mm`, or builds with MSVC. MinGW under Wine covers the Windows code with GCC. Pushing feature branches is not allowed, so the first macOS and MSVC build of Tasks 4–7 is CI after the merge, unless the user approves an exception at execution time: push `layer4f` once after Task 7, and dispatch `gh workflow run ci --ref layer4f -f jobs=macos-appleclang,windows-msvc,windows-mingw` (three jobs, well under the full run's cost). The controller asks before Task 6 starts.
