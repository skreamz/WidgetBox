# Gap batch 13: what is hard to change after 1.0 — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** close gaps 53a to 53f: control screens that take any key, mouse button or wheel, right colours on HDR targets through SDL_GPU, headings and links for screen readers, an empty and limited TimeField, an edit menu and public edit commands on text fields, and tooltips on disabled widgets.

**Architecture:** new values are appended to the existing enums and variants, and the two types that must change (`CapturedInput`, `TimeField`'s value) change now. SDL_GPU uses the shaders' existing `LinearScaled` mode. The text field's menu is built on first use from the code TextEdit's menu uses, moved to one shared place.

**Tech Stack:** C++26, SDL 3.4.22, Vulkan 1.1+, doctest, CMake/Ninja. No new dependency.

**Spec:** `docs/superpowers/specs/2026-12-31-gaps-b13-before-freeze-design.md`

## Global Constraints

- **Existing tests hold.** A task names any test it must edit, and why. Any other failing test is a bug in the change.
- **Same pixels:** UNORM and `_SRGB` targets stay bit for bit as they are.
- **New enum values go at the end; so do new struct fields, with defaults. No new virtual overload of an existing virtual name.**
- **Exact public names:** `isModifierKey`, `KeyEvent::position`, `PlatformBackend::keyAt`, `MouseButton`, `WheelDirection`, `CapturedInput::mods`, `CapturedInput::position`, `InputCaptureOptions::{mouse, wheel, modifierKeys, combinations, escapeCancels}`, `KeyBinding`, `KeyBindingButton`, `RenderTarget::sdrWhiteScale`, `AccessRole::{Heading, Link}`, `Widget::setAccessibleHeading`, `TimeField::{setClearable, setRange}`, `TextField::{setEditMenu, contextMenuOpening}`, `EditAction`, `Window::{performEdit, canPerformEdit}`.
- **A modifier key alone does nothing in any widget**, as today: no input-family change, no closed popup or hover card, no focus ring.
- **Every new text the user sees or hears is a `StringId`**, with its English text, its line in `docs/strings-template.strings` and in `examples/editor_shell/assets/fr.strings`.
- **Right to left:** anything new with a place of its own mirrors.
- **No allocation in a steady frame.** A TextField without an opened menu costs no widget. `widgetbox_hud_bench` stays within 5 % of its value before the batch. `widgetbox_hello_world`'s text section is 15,192,925 bytes in `build-gcc` before it.
- **Validation:** no Vulkan or SDL_GPU validation message in any new test.
- **Android and devices:** implementers never run adb, an emulator or the Android job.
- **No real system access in tests:** no session bus, real display, audio device or the machine's own fonts.
- **CI traps:**
  - no int-to-float conversion without a cast; no `std::map::at` with string_view; no range-for over a member of a temporary; `if constexpr` for constant conditions;
  - no `std::min`/`std::max` of two integer types; `x.template add<T>()` on a dependent object;
  - no parameter or local with the name of a member of its class or of an enclosing class (MSVC C4458, clang -Wshadow);
  - no ';' in a doctest test name; `WB_TEST_NOINLINE` on a test subclass's overrides when the file also creates the plain base widget.
- **Documentation.** Each public addition gets a doc comment, and a comment made untrue is corrected by the task that does it. Behaviour changes go in the release-notes list of `docs/superpowers/notes/2026-12-20-v1-gap-audit.md`.
- **Commands.** Build with `cmake --build build-gcc -j10` and check its output before testing (a failed build leaves old test programs that still pass). Test with `env -u DISPLAY -u WAYLAND_DISPLAY -u DBUS_SESSION_BUS_ADDRESS -u AT_SPI_BUS_ADDRESS ctest --test-dir build-gcc -R '<pattern>' --output-on-failure -j10`; GPU cases with the display left set, and a second time on AMD with `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/radeon_icd.json SDL_VIDEODRIVER=offscreen`. A skipped case is reported as skipped. New sources go into the CMake lists in alphabetical place.
- **Examples** carry no helper for anything this batch adds.

## Review Focus

1. **The player holds Shift to sprint and presses W**: the W binding still matches, and releasing Shift first leaves nothing stuck. Tests in Task 3.
2. **The capture is started by a click and takes mouse buttons**: the click that started it is not taken, and the taken press clicks nothing under the pointer when it is released. Tests in Task 2.
3. **A right-click in a field inside a dialog, a popup, a table cell being edited or the find bar**: the menu opens, the dialog or editor stays, the entry isn't committed or lost, and the focus returns to the field. Tests in Task 7.
4. **A time typed on the way to a valid one** ("1" on the way to "10:00" with a range from 09:00): no error is spoken for a moment, no signal, the entry goes on. Tests in Task 6.
5. **A disabled button in a toolbar whose parent has a tooltip, or that becomes enabled while its tooltip shows**: one tooltip, the nearest, and no hover look or signal while disabled. Tests in Task 9.

---

### Task 1: The missing keys, and where a key is

**Files:**
- Modify: `include/widgetbox/event.hpp`, `backend.hpp`, `shortcut.hpp`, `strings.hpp`, `sdl3.hpp`; `src/core/shortcut.cpp`, `strings.cpp`, `input.cpp` (family), `src/code/code_cards.cpp`, `src/sdl3/events.cpp`, `src/sdl3/platform.cpp`
- Test: `tests/core/test_shortcut.cpp`, `test_input_family.cpp`, `tests/sdl3/test_events.cpp` (its check that F13 is `Unknown` changes: F13 is a key now)

**Interfaces (produces):**

```cpp
enum class Key { /* as today */,
    LeftShift, RightShift, LeftCtrl, RightCtrl, LeftAlt, RightAlt, LeftSuper, RightSuper, CapsLock,
    Keypad0, Keypad1, Keypad2, Keypad3, Keypad4, Keypad5, Keypad6, Keypad7, Keypad8, Keypad9,
    KeypadDecimal, KeypadDivide, KeypadMultiply, KeypadSubtract, KeypadAdd, NumLock,
    NonUsBackslash, PrintScreen, ScrollLock, Pause,
    F13, F14, F15, F16, F17, F18, F19, F20, F21, F22, F23, F24 };
constexpr bool isModifierKey(Key k) noexcept;      // the eight Shift, Ctrl, Alt and Super keys
struct KeyEvent { /* as today */ Key position = Key::Unknown; };   // the US-layout key at that place
virtual Key PlatformBackend::keyAt(Key position);  // the key printed there; the default returns position
namespace wb::sdl3 { Key positionFromSdl(SDL_Scancode s); }
```

- `Shortcut::parse` and `text` know every new key ("LeftShift", "Keypad 5" shown, "Keypad5" parsed). `Shortcut::matches` for a modifier key ignores that key's own modifier flag, so `Shortcut{Key::LeftShift}` matches a press of it.
- Caps Lock and Num Lock count as modifier keys for the "does nothing alone" rule, but not for `isModifierKey`.
- Keypad digits keep typing through text input. No widget starts to navigate with them.

- [ ] **Step 1: Write the failing tests:** `"sdl3: modifier, keypad and extra keys map"` (a table of all new keycodes), `"sdl3: a key event tells its place"` (SDLK_Z at SDL_SCANCODE_W gives key Z, position W), `"shortcut: every key's name parses back"` (all enumerators but Unknown), `"shortcut: a modifier key matches with its own flag"`, `"input family: a modifier alone changes nothing"`, and `"code: a modifier alone keeps the hover card"`.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Check every `Key::Unknown` comparison in `src/` and each handler that treats "any key": a modifier alone must do what `Unknown` did.
- [ ] **Step 4: Run** the whole no-GPU suite. Expect PASS.
- [ ] **Step 5: Commit** `feat(input): modifier, keypad and extra keys, and a key's place`.

### Task 2: Capturing mouse buttons, the wheel and modifiers

**Files:**
- Modify: `include/widgetbox/input_capture.hpp`, `context.hpp` (its doc and swallow list), `src/core/input_capture.cpp`, `input.cpp`
- Test: `tests/core/test_input_capture.cpp`

**Interfaces (produces):**

```cpp
enum class MouseButton { Primary, Middle, Secondary, Back, Forward };  // PointerEvent::button's numbers
enum class WheelDirection { Up, Down, Left, Right };
struct CapturedInput {
    std::variant<std::monostate, GamepadButton, StickDirection, GamepadAxis, Key, MouseButton, WheelDirection> input;
    int gamepadId = 0;
    Modifiers mods{};               // held, for a key, a mouse button or the wheel
    Key position = Key::Unknown;    // the key's place
};
struct InputCaptureOptions { /* as today */
    bool mouse = false, wheel = false;
    bool modifierKeys = false;      // a modifier counts as the key
    bool combinations = true;       // modifiers held go into mods
    bool escapeCancels = false;     // with keys on
};
```

- With `modifierKeys` and `combinations`: a modifier is taken when it is released with nothing else pressed since; another key pressed first is taken with `mods`. Without `combinations` it is taken on its press, and `mods` stays empty. Without `modifierKeys` it routes as today and the capture goes on.
- Only a mouse is taken, never touch or a pen, and only a new Down. Its Down, Up and click reach nothing; moves still hover. A wheel notch is taken once, by its larger axis; the rest of that turn (0.25 s of `time()`) is swallowed.

- [ ] **Step 1: Write the failing tests:** one per rule above, and `"a capture started by a click does not take that click"`, `"a taken press clicks nothing on release"` (also with the pointer moved to another button, and in another window), `"Escape cancels with keys on"`, `"Ctrl then S gives S with ctrl"`, `"Ctrl alone gives LeftCtrl on release"`, `"a modifier held before the capture began"`.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `-R 'capture|input|gamepad|focus|drag'`. Expect PASS.
- [ ] **Step 5: Commit** `feat(input): capture mouse buttons, the wheel and modifiers`.

### Task 3: KeyBinding and KeyBindingButton

**Files:**
- Create: `include/widgetbox/key_binding.hpp`, `src/core/key_binding.cpp`, `tests/core/test_key_binding.cpp`
- Modify: `include/widgetbox/widgetbox.hpp`, `button_prompt.hpp` and its source, `strings.hpp`, `strings.cpp`, the CMake lists

**Interfaces (produces):**

```cpp
struct KeyBinding {
    std::variant<Key, MouseButton, WheelDirection> input = Key::Unknown;
    Modifiers mods{};
    bool physical = false;                       // input's Key is a place (KeyEvent::position)
    bool matches(const Event& e) const;
    std::string text(bool apple, const Strings& strings, PlatformBackend* platform = nullptr) const;
    std::string save() const;                    // "Ctrl+S", "Mouse Secondary", "Wheel Up", "@W" for a place
    static std::optional<KeyBinding> parse(std::string_view saved);
    static std::optional<KeyBinding> from(const CapturedInput& c, bool physical = false);
    friend bool operator==(const KeyBinding&, const KeyBinding&);   // Modifiers::primary not compared
};
explicit ButtonPrompt(KeyBinding binding, std::string label = {});
class KeyBindingButton : public Button {
    explicit KeyBindingButton(std::optional<KeyBinding> binding = std::nullopt);
    KeyBindingButton& setBinding(std::optional<KeyBinding> b);
    const std::optional<KeyBinding>& binding() const;
    KeyBindingButton& setCaptureOptions(const InputCaptureOptions& o);
    const InputCaptureOptions& captureOptions() const;
    KeyBindingButton& setPhysical(bool on);      // captured letters are bound by place
    KeyBindingButton& setCapturingText(std::string text);
    bool capturing() const;
    Signal<std::optional<KeyBinding>> captured;  // nullopt: cancelled
};
```

- `matches`: the press or release of that key, button, or a wheel notch that way. The binding's `mods` must be held on a press; other held modifiers don't matter, and a release never looks at modifiers.
- The button's default options: keys, mouse, wheel, modifierKeys, combinations and escapeCancels on; pad buttons are not taken as a result, but the pad's Back cancels. It follows BindingButton's rules for text, accessibility and being destroyed while it captures.
- A binding by place shows the key printed there (`keyAt`).

- [ ] **Step 1: Write the failing tests:** `"W matches while Shift is held"`, `"releasing Shift first still releases W"`, `"Ctrl+S needs Ctrl on the press only"`, `"save and parse"` (every key, button, direction, all modifier sets), `"a place shows the printed key"`, `"the button captures, reports and leaves the binding"`, `"destroying it while it captures"`, its accessible name in English and with marked strings, right to left.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Share BindingButton's capture code; do not copy it.
- [ ] **Step 4: Run** `-R 'binding|prompt|capture|strings|umbrella|mirror'`. Expect PASS.
- [ ] **Step 5: Commit** `feat(widgets): KeyBinding and KeyBindingButton`.

### Task 4: Right colours on float targets through SDL_GPU

**Files:**
- Modify: `include/widgetbox/sdl3.hpp`, `src/sdl3/draw_plan.cpp/.hpp`, `gpu_core.cpp/.hpp`, `effects.cpp`
- Test: `tests/sdl3/test_draw_plan.cpp`, `tests/sdl3/gpu/test_gpu_render.cpp`, `test_gpu_effects.cpp`, `tests/vulkan/gpu/test_vk_parity.cpp`, `test_vk_effect_parity.cpp`

**Interfaces (produces):**

```cpp
struct RenderTarget { /* as today */ float sdrWhiteScale = 1.0f; };  // not finite or <= 0: 1
OutputMode outputModeOf(SDL_GPUTextureFormat f);   // wb::sdl3 detail; one place for both calls
```

`R16G16B16A16_FLOAT`, `R32G32B32A32_FLOAT` and `R11G11B10_UFLOAT` are `LinearScaled`. `sceneTexture` in a float format is read as the Vulkan renderer reads its scene image; do the same and document it.

- [ ] **Step 1: Write the failing tests:** `"output mode of each target format"`; `"a float target gets linear light"` (opaque sRGB 128 reads 0.2159 ± 0.001; white at scale 2.5 reads 2.5; 50 % white over black reads 0.5); `"the white scale does nothing on UNORM and _SRGB"`; and parity of both renderers on a float target at scales 1 and 2.5 for text, gradients, layers, a backdrop over a scene, and a custom shader, within 0.004 of each other.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Layers stay sRGB-encoded inside, as on Vulkan; only the final pass converts.
- [ ] **Step 4: Run** the GPU suites on NVIDIA and on AMD. Expect PASS, and no existing pixel test edited.
- [ ] **Step 5: Commit** `feat(sdl3): linear light and a white scale on float targets`.

### Task 5: Headings and links

**Files:**
- Modify: `include/widgetbox/accessibility.hpp`, `widget.hpp`, `strings.hpp`; `src/core/accessibility.cpp`, `dialog.cpp`, `test_driver.cpp`, `strings.cpp`; `src/native/access_map.cpp`, `access_map_desktop.cpp`, `access_atspi.cpp`, `access_win32.cpp`, `access_mac.mm`, `access_ios.mm`, `android.cpp`; `WidgetBoxAccessibility.java`
- Test: `tests/core/test_access_tree.cpp`, `test_dialog.cpp`, `tests/native/test_access_map.cpp`, `test_access_map_desktop.cpp`, `test_access_atspi.cpp`, `test_access_win32.cpp`, `test_access_mac.mm`

**Interfaces (produces):** `AccessRole::Heading`, `AccessRole::Link` (appended); `void Widget::setAccessibleHeading(int level)`, clamped to 0..9, which sets the role Heading and `AccessInfo::level`; 0 clears both. `setAccessibleRole` set by the app wins over it.

| | Heading | Link |
|---|---|---|
| UIA | Text, with HeadingLevel (property 30173, 80051 to 80059) | Hyperlink (50005) |
| AT-SPI | role 83 "heading", attribute `level` | role 88 "link" |
| macOS | `AXHeading`, value = level | `AXLink` |
| iOS | the header trait | the link trait |
| Android | `setHeading(true)` (API 28 and later) | role description "link", from the strings |

- A Dialog's title is a part of role Heading, level 1, inside the dialog's node. The dialog keeps its name. No part without a title.

- [ ] **Step 1: Write the failing tests:** each row of the table that builds here, the clamp and clear rules, the app's role winning, a Link offers Activate when the widget takes activation, the Dialog's part (its rect, a changed and a translated title, none when empty), and TestDriver finding a heading by name and role.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Existing snapshot tests of dialogs gain the title's node: edit those lines only, and list them in the report.
- [ ] **Step 4: Run** `-R 'access|dialog|native|driver|strings'`, then the Wine job is the controller's. Expect PASS.
- [ ] **Step 5: Commit** `feat(a11y): headings and links`.

### Task 6: TimeField, empty and limited

**Files:**
- Modify: `include/widgetbox/date_field.hpp`, `src/core/date_field.cpp`, `strings.hpp`, `strings.cpp`
- Test: `tests/core/test_date_field.cpp` (edited for the new value type and the empty default), `test_strings_widgets.cpp`, `test_forms_mirror.cpp`

**Interfaces (produces):**

```cpp
explicit TimeField(std::optional<TimeOfDay> time = std::nullopt);
TimeField& setTime(std::optional<TimeOfDay> t);
std::optional<TimeOfDay> time() const;
Signal<std::optional<TimeOfDay>> timeChanged;
TimeField& onTimeChanged(std::function<void(std::optional<TimeOfDay>)> fn);
TimeField& setClearable(bool on);   // default true
bool clearable() const;
TimeField& setRange(std::optional<TimeOfDay> earliest, std::optional<TimeOfDay> latest);
std::optional<TimeOfDay> earliest() const; std::optional<TimeOfDay> latest() const;
```

- Empty shows "--" in each number segment and the AM name dimmed; `text()` is "". Its accessible value is empty.
- Delete or Backspace empties the field when clearable, and emits nullopt once. `setTime(nullopt)` works whatever `clearable` says.
- The first digit or step in an empty field starts from `earliest` when set, else 00:00, and then applies.
- `earliest` after `latest` means over midnight. Both ends are allowed. The seconds count.
- A shown time outside the range isn't emitted and `time()` keeps the last good one. The invalid reason appears when the current segment is complete, the user moves on or the focus leaves, not after the first of two digits. A step goes to the next allowed value of that segment, and past the end it stops. When the focus leaves an invalid field, the entry and the reason stay, as in DateField.
- Reasons: "Before the earliest time 09:00", "After the latest time 17:30", "Not between 22:00 and 06:00", in the field's own clock format.

- [ ] **Step 1: Write the failing tests:** one per rule; `"typing 10 into a field from 09:00 shows no error on the way"`; ranges over midnight at both ends, with a 12-hour clock; a `setRange` that makes the present time invalid; a screen reader's Increment in an empty field; a handler that destroys the field.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `-R 'TimeField|DateField|strings|mirror|region|theme_file'`. Expect PASS.
- [ ] **Step 5: Commit** `feat(widgets)!: a TimeField can be empty and has a range`.

### Task 7: The text field's edit commands and menu

**Files:**
- Modify: `include/widgetbox/text_field.hpp`, `src/core/text_field.cpp`, `text_edit_popups.cpp`
- Create: `src/core/edit_menu.hpp/.cpp` (the menu's lifetime and items, taken from TextEdit, used by both), `tests/core/test_text_field_menu.cpp`

**Interfaces (produces):** on TextField, public: `void copy(); void cut(); void paste(); void undo(); void redo(); bool canUndo() const; bool canRedo() const; TextField& setEditMenu(bool on); bool editMenu() const; Signal<Menu&> contextMenuOpening;`

- The commands act as the keys do: through the gate, `changed` emitted, nothing in read-only mode or without a platform. NumberField's and ComboBox's own rules hold.
- The menu is on by default, and made at the first context click, menu key or touch bar's More. Items: Undo, Redo, separator, Cut, Copy, Paste, separator, Select All, each enabled by state; read-only leaves out Undo, Redo, Cut and Paste; a password field's Cut and Copy are off.
- A right-click focuses the field. Outside the selection it puts the caret there; inside, it keeps the selection. On a field that can't take focus, or is disabled, the ancestors' menus apply.
- The app's own `setContextMenu` on the field wins. `setEditMenu(false)` gives the ancestors' menus back.
- While its menu is open, the field counts as still being edited: no blur commit, no close of an in-place editor, ComboBox list or DateField popup.

- [ ] **Step 1: Write the failing tests:** each rule; the menu in a Dialog, a Popup, a table cell's editor, a PropertyGrid row, the find bar and a NumberField with half-typed text (nothing committed, focus back, then Paste lands); two fields after one another; the field destroyed with its menu open, and by an item's handler; right to left.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** TextEdit's menu tests stay unedited.
- [ ] **Step 4: Run** the whole no-GPU suite. Expect PASS.
- [ ] **Step 5: Commit** `feat(text): a TextField's edit menu and public edit commands`.

### Task 8: An app's Edit menu

**Files:**
- Modify: `include/widgetbox/widget.hpp`, `context.hpp`, `text_field.hpp`, `text_edit.hpp`, `src/core/focus.cpp`, `text_field.cpp`, `text_edit.cpp`
- Test: `tests/core/test_perform_edit.cpp` (new)

**Interfaces (produces):**

```cpp
enum class EditAction { Undo, Redo, Cut, Copy, Paste, SelectAll };
bool Window::performEdit(EditAction a);              // false: nothing did it
bool Window::canPerformEdit(EditAction a) const;
// Widget, protected, for a custom text widget; the defaults return false.
virtual bool performEditAction(EditAction a);
virtual bool canPerformEditAction(EditAction a) const;
```

The target is the focused widget, or the one the focus returns to when a menu, a menu bar or a popup of the window has it; the nearest ancestor that can do the action takes it. A modal above that widget makes the answer false.

- [ ] **Step 1: Write the failing tests:** from a MenuBar's command with the caret in a TextField, a TextEdit, a ComboBox and the find bar; no text widget focused; under a modal; a read-only field; a custom widget; a command updater that calls `canPerformEdit` while its menu opens.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `-R 'edit|menu|focus|command'`. Expect PASS.
- [ ] **Step 5: Commit** `feat(core): Window::performEdit, for an app's Edit menu`.

### Task 9: Tooltips on disabled widgets, and none while carrying

**Files:**
- Modify: `include/widgetbox/widget.hpp`, `test_driver.hpp`, `src/core/input.cpp`, `popup.cpp`
- Test: `tests/core/test_tooltip.cpp`, `test_test_driver.cpp`, `test_drag_drop.cpp`

- A mouse or pen resting on a disabled widget starts the tooltip of the nearest ancestor-or-self that has one, with the same delay, place and ending rules. `tooltipAt` is asked too.
- The widget still gets no `Hovered`, no hover signal or feedback, no cursor and no event.
- Enabled or disabled while its tooltip waits or shows: the tooltip stays, unless its text changes.
- During any drag, sticky ones included, no hover or focus tooltip opens and one that shows hides. `Window::showTooltip` still works.

- [ ] **Step 1: Write the failing tests:** each rule, and a disabled Button in a Toolbar with a tooltip, a whole disabled form, a disabled tab's text cut short, a layout that moves a disabled widget under a resting mouse.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Tests that state "a disabled widget shows no tooltip" change; list them in the report.
- [ ] **Step 4: Run** the whole no-GPU suite. Expect PASS.
- [ ] **Step 5: Commit** `feat(core): tooltips on disabled widgets, and none while something is carried`.

### Task 10: The examples

**Files:** `examples/game_ui/core/` (settings screen, HUD screen and its commands), `examples/inventory/screen.cpp`, `examples/editor_shell/main.cpp`, `examples/dashboard/main.cpp`, their smoke checks

- [ ] **Step 1: game_ui:** each action has a `KeyBinding` beside its pad button, shown and changed through a `KeyBindingButton`. The HUD tests its input with `matches`; WASD is bound by place. Two actions can't share a binding: the old one loses it, and the screen says so. The "Left click" label goes. The tour rebinds sprint to Left Shift and fire to the right mouse button, and both work in the HUD.
- [ ] **Step 2: inventory:** remove the `dragActive()` check in `makeTip`. The pad smoke still sees no card while an item is carried.
- [ ] **Step 3: editor_shell:** Cut, Copy and Paste in the Edit menu through `performEdit`, enabled through `canPerformEdit`. Undo and Redo go to a focused text field that can do them, else to the scene. The smoke pastes into a name field from the menu.
- [ ] **Step 4: dashboard:** `setAccessibleHeading(1)` on the page title, 2 on the card titles; the smoke counts them.
- [ ] **Step 5: Run** `-R 'example_|game_ui|inventory|editor_shell|dashboard'` with the display set. Expect PASS.
- [ ] **Step 6: Commit** `examples: key rebinding, an Edit menu for text, headings`.

### Task 11: Guides and notes

**Files:** `docs/guides/game-input.md` (sections 13 and 16), `embedding-sdl3.md`, `accessibility.md`, `editing-widgets.md`, `testing.md`, `README.md`, `include/widgetbox/event.hpp`, `accessibility.hpp`, `backend.hpp`, `docs/superpowers/notes/2026-12-20-v1-gap-audit.md`, `2026-12-31-v1-final-gap-audit.md`

- [ ] **Step 1:** Guides for each new feature, with code that a test compiles where the guide has such a test. `embedding-sdl3.md` says that HDR10 (PQ) swapchains aren't supported.
- [ ] **Step 2:** On `Key`, `AccessRole`, `AccessAction`, `Cursor` and `CapturedInput`, and in a short new README section, "Versions": they may gain values in a 1.x release, so a `switch` or visitor over them needs a default.
- [ ] **Step 3:** README's 15.6 MB becomes 15.7 MB. `app_vulkan.hpp`'s comment no longer offers `renderToImage`.
- [ ] **Step 4:** The release notes, as the design's Compatibility section lists them, and the hardware checklist: headings and links read aloud on each platform, an HDR screen through SDL_GPU, WASD on a French layout.
- [ ] **Step 5:** Run `cmake --build build-ci-docs --target widgetbox_docs_check`. Expect PASS.
- [ ] **Step 6: Commit** `docs: batch 13`.

### Task 12: Wrapped text keeps each glyph on its line

Added 2027-01-01, after a report from a user of the library. Runs before Task 11.

**Files:** `src/core/widget_text.cpp`, the single-run shaping that fills `GlyphRun::lines` if it has to, `tests/core/` or `tests/text/` beside the existing alignment tests

**Problem:** for plain text of several lines, `lineOfQuad` takes the line whose band holds the centre of a glyph's quad. A dot below an Arabic letter can have its centre in the next line's band, so it moves with that line and widens it.

- A glyph's line comes from the shaped text (its lines' `glyphEnd`), as `richShifted` does, and never from its height. That holds for `placeLines` and for the shift, at every `lineHeight`, and for every caller of the plain path.
- Texts that were placed right stay as they are, pixel for pixel. A steady frame still allocates nothing.

- [ ] **Step 1: Write the failing tests:** a fake run whose dot lies in the next line's band, for start, centre and end, left to right and right to left; the same with `lineHeight` 1.0 and 1.25; a label of wrapped Arabic with the test fonts, if one of them has separate dots, where every glyph's shift is its own line's.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement,** and correct `placeLines`'s comment. Remove `lineOfQuad` if nothing uses it.
- [ ] **Step 4: Run** `-R 'text|label|align|wrap|bidi|alloc'` and the GPU text tests. Expect PASS.
- [ ] **Step 5: Commit** `fix(text): a wrapped line keeps its low marks`.

### Task 13: A touch drag from a disabled widget scrolls

Added 2027-01-01, after a report from a user of the library. Runs before Task 11.

**Files:** `src/core/input.cpp`, `gesture` sources as needed, `tests/core/` beside the touch scrolling tests, `docs/guides/gestures.md`

**Problem:** a touch press on a disabled widget ends at once (`enabledOrNull(hitTest(...))` is null), so a list of disabled buttons can't be scrolled by a drag.

- A touch or pen drag that starts on a disabled widget scrolls the nearest enabled scrolling ancestor, as one that starts on an enabled widget does: fling, nested areas and the stop of a running fling included.
- Nothing else changes. A tap there stays dead: no handler, click, focus, pressed or hover look, no double tap, touch hold or context menu, for the disabled widget and for any ancestor (a tap on a disabled button in a clickable row does not click the row). Nothing below it in the stack gets the press. No drag and drop starts.
- A widget disabled by its parent counts as disabled. A disabled scroll area does not scroll.
- The wheel over a disabled widget follows the same rule; check what it does today.

- [ ] **Step 1: Write the failing tests:** the drag from a disabled button scrolls as far as from an enabled one; a tap is dead, also in a clickable row; a hold opens no menu; nested areas; a fling and its stop; a disabled scroll area; the widget enabled, disabled or removed in mid-drag; a modal above; the wheel.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Document the rule in `gestures.md` and on `Widget::setEnabled`.
- [ ] **Step 4: Run** `-R 'gesture|touch|scroll|tap|drag|input|popup|carousel'`. Expect PASS.
- [ ] **Step 5: Commit** `fix(input): a drag from a disabled widget scrolls`.

## After the tasks (done by the controller)

- [ ] A whole-branch review on the most capable model, one fix wave, and a re-review of the fixes.
- [ ] No-GPU suite, GPU suites on AMD and NVIDIA, lavapipe, ASan, TSan, clang, libc++, gcc 15, nocode, docs, Wine, and the Android job with its extended steps.
- [ ] `widgetbox_hud_bench` and `widgetbox_hello_world`'s size against the values above.
- [ ] Mark gaps 53a to 53h done in the audit note, with their commits. New README screenshots only where a picture changed, shown to the user first.
