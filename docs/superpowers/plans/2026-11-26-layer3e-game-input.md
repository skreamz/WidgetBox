# WidgetBox Layer 3e: Game Navigation and Input (focus maps and memory, the screen stack, gamepad bindings, device families and button prompts, scaling presets and overscan, and touch controls) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:**
- One player drives every screen with a gamepad, keyboard and mouse, or touch.
- Focus follows explicit maps where the author gave them, and the spatial guess elsewhere.
- Focus is remembered per screen and per container, and a screen stack restores it on back.
- Shoulder buttons switch tabs. Any button or trigger can be bound to a command.
- Button prompts show the current device family's icons and switch live.
- Desktop, TV, handheld and phone presets set scale, target sizes, text size and safe margins at runtime, with TV overscan.
- A virtual stick and touch buttons work with several fingers at once, and show only while touch is in use.
- A host with its own input feeds everything through the same core entry points that `wb::sdl3::Platform` uses.

(design §2 goals 6 and 7, goal 8's touch controls, §6 "3e" and "Input from any host").

**Architecture:**
- **The core event API grows** analog axes (sticks and triggers), more buttons, a repeat flag, gamepad devices with a type, and a virtual-gamepad id.
  - The Context keeps a device registry and a GPU-free `detail::GamepadState`. Polled in `update()`, it turns the left stick and the triggers into button events with hysteresis, repeats held directions from `Context::time()`, and tracks the input family.
  - The family is the last real device used, behind dead zones.
  - Nothing here allocates per frame or uses timers.
- **Navigation stays in `Window`.** `navigateSpatial` becomes a walk out through focus groups: the focused widget's explicit neighbour, then a search in the innermost group, then that group's neighbour and wrap rule, then the next group out.
  - Groups remember their last focused descendant.
  - `Widget::enterFocus()` is the single "focus into this subtree" rule, and the screen stack, tabs, neighbours and groups all use it.
- **New widgets are ordinary widgets on the 3d paint helpers:** `ScreenStack`, `ButtonPrompt`, `VirtualStick`, `TouchButton` and `TouchControls`. They are skinnable through parts.
  - Prompt icons come from a per-theme table, which theme files fill with an `@prompts` block.
  - A missing icon falls back to a built-in vector glyph, so prompts are crisp at every scale and need no asset licence.
- **Presets are Context state.** The effective `userScale()` is the host's scale times the preset's. Text is scaled at style resolution, a minimum target size is applied at measure, and overscan and safe margins are folded into `Window::contentRect()`.

**Tech Stack:** As 3d: the C++26 common subset, CMake 4.4, Ninja, doctest 2.4.12, Vulkan-Headers `vulkan-sdk-1.4.363.0`, the Vulkan 1.1 floor, SDL 3.4.18, lavapipe and the validation layer in CI, and NDK r30. No new shader stage and no new dependency. Compilers: GCC 16.2, Clang 23, AppleClang and MSVC (CI).

**Spec:** `docs/superpowers/specs/2026-10-31-layer3-game-kit-design.md`. This plan implements:
- §2 goal 6 in full;
- §2 goal 7 in full;
- §2 goal 8's last bullet (touch controls);
- §2 goal 1's "never looks soft" for prompts and touch controls;
- §4 "hitches (allocation spikes, relayout every frame …)";
- §5 (core GPU-free; bounds counted; injectable clock; the Android rule);
- §6 "3e", "Button prompt device detection" and "Input from any host";
- §7 Layer 1 gamepad focus navigation and touch basics, which this builds on;
- §8 "A screen push with an animated transition never relayouts more than the screens involved", "Behaviour tests for … focus maps and memory, prompt switching", zero steady-state allocation, scales 1x to 3x, renderer parity and the three checkers.

**Depends on** 3d, merged to `main` (928196d). The branch is `layer3e`.

## Global Constraints

- **Inherited from 3d's Global Constraints** (verbatim in intent):
  - the C++26 subset;
  - the library bans: `std::filesystem`, `std::format`, `std::regex`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `std::expected`, `std::span::at`, and any C++23 library feature missing from the NDK's or Apple's libc++;
  - MIT; ASCII-only public headers; `-Werror`;
  - doctest test names contain no `;`; no enumerator is named `None`;
  - every new target calls `wb_set_warnings`;
  - module boundaries: core stays GPU-free and OS-free; SDL code stays in `wb::sdl3`; Vulkan code stays in `wb::vulkan`;
  - bounds are counted, never wall-clock. All input timing (repeat, hold, transitions) comes from `Context::time()`, which tests drive through `update(dt)`.
- **Android:** Android testing runs only through `cmake -DJOB=android -P tools/ci/run.cmake` on the isolated test emulator; never a bare adb; never touch emulator-5554, emulator-5556 or device 3B15AB00E3K00000. Never push.
- **MSVC is CI-only. Use these local proxies:**
  - GCC builds with `-Wshadow`, and every task must be clean under it.
  - No local may be named after a member, whether inherited or of an enclosing class. Never name a local `focused`, `blurred`, `destroyed`, `pressed`, `released`, `held`, `moved` or `scrolled` inside `Widget` subclasses or their `Impl`s.
  - A public float field that takes literals is `wb::OptionalFloat` or a plain `float`, never `std::optional<float>`.
  - No implicit narrowing: `static_cast` where float meets int, where 64 bits meet 32 bits, and on SDL's `Sint16` axis values (C4244/C4267).
  - A test target that calls `std::getenv` or `fopen` gets `_CRT_SECURE_NO_WARNINGS` under MSVC.
  - The MinGW lesson from 3d: never use `%zu` (or other C99 length modifiers) in `SDL_Log` or printf-style formats. Cast to `unsigned long long` and use `%llu`.
- **The `Event` variant grows by one alternative** (`GamepadAxisEvent`). Every exhaustive `std::visit` over `Event` must handle it, and each one is listed in the Task 1 report.
- **Existing behaviour is the default.**
  - With no preset set, no focus group, no neighbour and no screen stack, every existing test passes unchanged, and layout and paint are byte-identical: the desktop preset is the identity.
  - The new gamepad buttons and axis events reach only code that asks for them.
  - The only changed default is that `wb::App` starts mobile apps in the Touch family (Task 2).
- **Nothing allocates per steady-state frame:**
  - the gamepad poll, repeats and stick synthesis;
  - a held touch button's hold and repeat;
  - a dragged stick;
  - prompt painting;
  - family checks.
  - Growth may allocate: a new device, a first press of a button, a family switch that relayouts prompts, and a push or pop. The allocation counter proves it with 3a's convention.
- **No new timers for input.** Hold and repeat are polled in `update()` against `Context::time()`. `Context::addTimer` allocates and is not used for them.
- **Lifetime:** every widget pointer this layer stores, whether a neighbour, a group's memory, a screen or a stick's capture, is watched through the widget's `destroyed` signal (the `Dialog::setReturnFocus` pattern). It is cleared before the widget dies, and it is never focused while ineligible (hidden, disabled, pending removal, in another window, or outside the modal region).
- **Builds and verification** (3b to 3d rules):
  - Each verification step first confirms that `cmake --build <dir>` exited 0. A failed build leaves ctest running stale binaries, which pass falsely.
  - Use `--no-tests=error`.
  - Send sanitizer and GPU output to a log. Check `echo $?` and `grep -c "runtime error"`, and for TSan `grep -c "WARNING: ThreadSanitizer"`.
  - Local jobs: `cmake -DJOB=<default|shaders|nocode|tsan|libcxx|lavapipe|android> -P tools/ci/run.cmake`.
  - The `lavapipe` job runs here with `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/radeon_icd.json` (RADV).
  - Report a step that was not run as **not run**.
  - Never build into an existing `build-*` directory a job does not own.

## Review Focus

1. **A soft keyboard or Android Back while playing by touch.**
   - Cases:
     - typing into a `TextField` with the on-screen keyboard (KeyEvents for Backspace and Enter arrive);
     - the Android Back key;
     - `TextInputEvent` and `TextEditingEvent`.
   - Expected: the family stays Touch. The prompts do not flip to keycaps, and the touch controls do not vanish mid-typing.
   - Tests (Task 2):
     - "keys from a soft keyboard while a text field is focused keep the Touch family";
     - "Back and text input never switch the family".
2. **Focus targets that went away.**
   - Cases: an explicit neighbour, a group's remembered widget, or a screen's remembered widget that is destroyed, hidden, disabled, moved to another window, or now outside a modal dialog's region.
   - Expected:
     - it is never focused;
     - navigation falls through to the next rule (Decisions "Navigation");
     - a destroyed target is forgotten before it dies, and ASan stays clean.
   - Tests:
     - Task 4: "a neighbour that is hidden, disabled or destroyed falls back to the spatial guess", "a remembered widget that was destroyed is forgotten and entering the group focuses its first", "a modal dialog confines neighbours and memory to its region";
     - Task 6: "a screen whose remembered widget was removed focuses its first on pop".
3. **Held input that loses its source.**
   - Cases:
     - a gamepad unplugged while the D-pad or a stick direction is held;
     - the focused widget removed during a repeat;
     - the window destroyed during a repeat;
     - a stick parked at 0.7 forever;
     - a 10-second `dt` spike during a repeat.
   - Expected:
     - removal releases every held direction and trigger of that pad, with one synthesised up each, and repeats stop;
     - a dt spike produces at most one repeat per update, not a burst;
     - a parked stick repeats at the interval and never floods.
   - Tests (Task 3):
     - "unplugging a pad releases its held directions and stops the repeat";
     - "a large dt yields one repeat per update";
     - "a stick held past the threshold repeats like the D-pad".
4. **Touch controls that lose their finger.**
   - Cases:
     - `Cancel`;
     - the family switching to a gamepad mid-drag;
     - the control hidden or removed mid-drag;
     - a second finger landing on an active stick;
     - a finger sliding off a button.
   - Expected:
     - the value returns to zero and `released` fires exactly once;
     - the virtual gamepad releases its held button and axis;
     - a second finger on an active stick is ignored and can still press a button.
   - Tests (Task 9):
     - "Cancel, hiding and removal release the stick once and zero its virtual axes";
     - "a second finger cannot steal an active stick but presses a button at once";
     - "a family switch releases every held touch control".
5. **Back at the bottom of a screen stack, and back during a transition.**
   - Cases:
     - B, Escape or Android Back on the bottom screen;
     - two B presses inside one exit transition;
     - a push during a pop's transition.
   - Expected:
     - on the bottom screen, back is not consumed, so `Window::backRequested` and `App::onBack` still run (Android exits) and a binding on B still fires;
     - two quick pops leave the right screen visible and focused;
     - an interrupted transition finishes at once, and no screen is left half-faded or hidden-but-top.
   - Tests (Task 6):
     - "back on the bottom screen is not consumed";
     - "two pops inside one transition settle on the right screen";
     - "a push during a pop's transition finishes the pop first".

---

## Decisions

### Events and devices (Task 1)

- **New entries in `include/widgetbox/event.hpp`** (appended, so existing enumerator values do not change):
  - `GamepadButton` gains `LeftStick, RightStick, Guide, Misc, Touchpad, LeftTrigger, RightTrigger`.
  - `enum class GamepadAxis : std::uint8_t { LeftX, LeftY, RightX, RightY, LeftTrigger, RightTrigger };`
  - `struct GamepadAxisEvent { GamepadAxis axis; float value = 0; int gamepadId = 0; };`
    - Sticks run from -1 to 1, with +Y down (SDL's convention). Triggers run from 0 to 1.
    - The Context clamps the value. NaN becomes 0.
    - It joins the `Event` variant after `OsDropEvent`.
  - `GamepadEvent` gains `bool repeat = false;` after `gamepadId`. Existing three-field initialisers still compile.
  - `enum class GamepadType : std::uint8_t { Generic, Xbox, PlayStation, Nintendo };`
  - `struct GamepadDeviceEvent { int gamepadId = 0; bool connected = true; GamepadType type = GamepadType::Generic; std::string name; };`
  - `inline constexpr int kVirtualGamepadId = -1;`
    - Events with this id come from touch controls (Task 9).
    - They navigate, activate and trigger bindings like any pad.
    - They never switch the input family, and they are not in `gamepads()`.
- **Triggers as buttons.**
  - `LeftTrigger` and `RightTrigger` button events are synthesised from the trigger axes (Task 3).
  - A host with digital triggers only queues those `GamepadEvent`s directly.
  - A host must not do both for one pad, as documented.
- **Device entry:** `void Context::queueGamepadDevice(GamepadDeviceEvent e);`.
  - It goes into the same queue as `queueEvent`, so a pad's "added" is routed before its first button.
  - It is UI-thread only, like `queueEvent`.
  - An "added" for a known id updates its type and name. A "removed" for an unknown id is ignored.
- **Device queries and signals** on `Context`:
  - `struct GamepadInfo { int id; GamepadType type; std::string name; };`
  - `std::span<const GamepadInfo> gamepads() const;` in connection order.
  - `Signal<const GamepadInfo&> gamepadConnected;` and `Signal<int> gamepadDisconnected;`, both emitted while routing.
- **Axis routing.**
  - A `GamepadAxisEvent` routes like a `GamepadEvent`: to the focused widget, bubbling; with nothing focused, to the modal.
  - Only if no widget consumes it does `detail::GamepadState` see it (Task 3).
- **SDL** (`src/sdl3/events.cpp` and `src/sdl3/platform.cpp`):
  - `gamepadButtonFromSdl` maps `LEFT_STICK`, `RIGHT_STICK`, `GUIDE`, `MISC1` and `TOUCHPAD`. Paddles stay dropped.
  - `SDL_EVENT_GAMEPAD_AXIS_MOTION` becomes a `GamepadAxisEvent` for `lookup(0)`.
    - Sticks: `value / 32767.f`, clamped to [-1, 1].
    - Triggers: `value / 32767.f`, clamped to [0, 1].
  - `SDL_EVENT_GAMEPAD_ADDED` and `REMOVED`, still opened and closed by `Platform`, now also call `queueGamepadDevice`, with the type from `SDL_GetGamepadType` and the name from `SDL_GetGamepadName`. The type map:
    - `XBOX360` and `XBOXONE` give Xbox;
    - `PS3`, `PS4` and `PS5` give PlayStation;
    - `NINTENDO_SWITCH_PRO` and the three `JOYCON` types give Nintendo;
    - everything else gives Generic.
  - The pure mapping is `GamepadType gamepadTypeFromSdl(SDL_GamepadType)` in `sdl3.hpp`, unit-tested without a device.

### Input families (Task 2)

- **The family type:** `enum class InputFamily : std::uint8_t { KeyboardMouse, Touch, Xbox, PlayStation, Nintendo, Gamepad };`. `Gamepad` means a generic pad.
- **Context API:**
  - `InputFamily inputFamily() const;` (default `KeyboardMouse`);
  - `void setInputFamily(InputFamily f);`
  - `Signal<InputFamily> inputFamilyChanged;`
  - A real change requests a redraw of every window. A repeat of the current family is silent.
- **What switches the family** (checked as each event is routed, before dispatch):
  - A gamepad button down that is not a repeat switches to the pad's family, from `gamepads()` (`Gamepad` if the id is unknown). So does a stick or trigger axis with |value| ≥ **0.5**.
  - A touch or pen `PointerEvent` Down switches to Touch.
  - Keyboard and mouse switch to `KeyboardMouse`:
    - a mouse button Down;
    - a wheel `ScrollEvent`;
    - mouse `Move`s whose summed distance since the family last left `KeyboardMouse` reaches **8 layout units**;
    - a `KeyEvent` down that is not a repeat.
- **Exceptions:**
  - `Key::Back` never switches.
  - `TextInputEvent` and `TextEditingEvent` never switch.
  - While the family is Touch and a text-input widget is focused, `KeyEvent`s do not switch, because they come from the soft keyboard.
  - `kVirtualGamepadId` never switches.
  - Disconnecting the active pad does not switch. The game decides what to show.
- **The starting family.**
  - `wb::App` calls `setInputFamily(InputFamily::Touch)` when `mobile()`.
  - `wb::sdl3::Platform` does not guess.
  - Embedded hosts set the family themselves.

### Gamepad state: stick and trigger synthesis, and repeat (Task 3)

- **Owner and timing.** `detail::GamepadState` (`src/core/gamepad_state.{hpp,cpp}`) is owned by the Context. It is polled in `update()` after timers and before animations (the update-order comment in `context.hpp` gains the line).
- **Left stick to D-pad.**
  - Only `LeftX` and `LeftY` drive it. The dominant axis wins, so one direction at a time.
  - A direction presses at |value| ≥ **0.5** and releases at < **0.35**.
  - A dominant-axis change releases the old direction and presses the new one.
  - A press or release becomes a `GamepadEvent{DPad*, down, id}`, routed like a real one.
  - The right stick is never synthesised.
- **Triggers to buttons:** a trigger presses at ≥ **0.5** and releases at < **0.35**, becoming `LeftTrigger` or `RightTrigger` button events.
- **Repeat.**
  - Only the four D-pad directions repeat, whether real or synthesised, after **0.4 s** and then every **0.1 s**.
  - Repeats are `GamepadEvent{…, repeat = true}`, routed to the focused window.
  - `void Context::setNavRepeat(double delaySeconds, double intervalSeconds);` changes the timing. A delay ≤ 0 or non-finite disables repeat, and the interval is clamped to ≥ 1/240 s.
  - One update yields at most one repeat per held direction, so a dt spike never bursts.
  - A real and a synthesised press of the same direction on one pad count as one hold.
- **Release on removal:** a removed pad releases its held directions and triggers, one up each, before `gamepadDisconnected`.
- **Same-update delivery.**
  - Synthesised events and events queued while routing (Task 9's virtual pad) are routed in the same `update()`.
  - `routeEvents` drains its queue to empty, at most **8** passes; anything left waits for the next update.
  - The queue keeps its capacity, so it does not allocate in steady state.
- **Existing consumers.** Built-in handlers that act on a button press (A activate; B dismiss, reject or cancel) ignore `repeat`. That covers `focus.cpp`, `dialog.cpp`, `popup`, `drag_drop.cpp`, `menu.cpp`, `toolbar.cpp` and `item_view.cpp`. D-pad consumers (`Slider`, `ScrollArea`, `Dropdown`, `Menu`, `GridView`) do take repeats.

### Navigation: neighbours, groups and memory (Task 4)

- **Types and setters** (`widget.hpp`):
  - `enum class NavDirection : std::uint8_t { Up, Down, Left, Right };`
  - `enum class FocusWrap : std::uint8_t { Escape, Stop, Wrap };`
  - `struct FocusGroup { FocusWrap horizontal = FocusWrap::Escape, vertical = FocusWrap::Escape; bool remember = true; };`
  - `Widget& setFocusNeighbor(NavDirection d, Widget* target);` (null clears it)
  - `Widget& blockFocus(NavDirection d);` (navigation in `d` stays put, consumed)
  - `Widget& setFocusGroup(std::optional<FocusGroup> g);` and `const FocusGroup* focusGroup() const;`
  - Storage is a lazily allocated `std::unique_ptr<detail::FocusNav>` on Widget, so widgets without these settings pay one pointer.
- **`bool Widget::enterFocus();`**
  - If this widget is itself eligible, focus it.
  - Otherwise, if it is a remembering group with an eligible remembered descendant, focus that.
  - Otherwise focus the first descendant Tab would stop at (`Window::focusFirstIn`).
  - Return whether focus moved here or inside.
  - It shows no focus ring by itself; `focusVisible` is unchanged.
- **Memory.** Every `setFocus(w)` records `w` in each remembering group among its ancestors, clearing the record if `w` dies. Memory never moves focus by itself.
- **`navigateSpatial(dir)` order.** "Eligible" means `drawn()`, enabled, focusable, in this window and in the modal region.
  1. The focused widget's neighbour for `dir`:
     - `blockFocus` consumes the move and stays put;
     - an eligible target, or a target whose `enterFocus()` succeeds, wins;
     - an ineligible target is ignored.
  2. Let G be the innermost group containing the focused widget (or the whole window when there is none). Search G's candidates with today's cone and score.
     - A winner inside a different, nested remembering group H, where focus is not already inside H, is redirected through `H.enterFocus()`.
  3. If there is no winner, take G's own neighbour for `dir` (as step 1), then G's wrap for the axis:
     - `Stop` consumes the move and stays put.
     - `Wrap` picks, among G's candidates whose rects overlap the focused rect's band across `dir`, the one farthest against `dir`. If none overlap, it takes the lowest `primary + 2 * perp` over all of G.
     - `Escape` repeats step 2 with G as the next group out.
  4. With no group left, return false (today's "not consumed").
- **Unchanged:** Tab and Shift+Tab ignore groups and neighbours. Nothing focused still focuses `list.front()`.

### Bindings and tabs (Task 5)

- **Command API** (`command.hpp`):
  - `Command& setGamepadButton(std::optional<GamepadButton> b);` and `const std::optional<GamepadButton>& gamepadButton() const;`
  - `[[nodiscard]] KeyBinding CommandRegistry::bindButton(GamepadButton b, ShortcutScope scope, std::function<bool()> handler, KeyBinding::Priority p = KeyBinding::Normal);`
  - `std::vector<Command*> CommandRegistry::commandsForButton(GamepadButton b) const;`
- **Routing of a `GamepadEvent` down that the focused chain did not consume.** Scopes are searched as for keys: widget scopes innermost out, then window, then application, then Fallback.
  - For the D-pad and A, built-in navigation or activation runs first, then bindings if it did nothing.
  - For every other button, bindings run first, then the built-ins.
  - Repeats reach only commands with `autoRepeat()` and handlers bound through `bindButton`. In practice only D-pad buttons repeat.
  - Up events never trigger bindings.
- **Tabs.**
  - `TabView` takes `LeftShoulder` and `RightShoulder` bubbled from inside it (including its bar) and selects the previous or next page, wrapping.
    - It emits `currentChanged`, as a user gesture.
    - It focuses the new page through `enterFocus()`, falling back to the bar.
    - Nested TabViews: the innermost wins.
  - `TabView& setShoulderSwitching(bool on)`, default true; off, the shoulders bubble on.
  - A focused bare `TabBar` takes shoulders as it takes Left and Right.
  - TabView's existing Ctrl+Tab path also uses `enterFocus()`, so a page set as a remembering group returns to its last widget.

### The screen stack (Task 6)

- **API** (`include/widgetbox/screen_stack.hpp`), `class ScreenStack : public Widget`:
  - Creating screens:
    - `template <class T, class... A> T& push(A&&... args);` (creates a screen and pushes it; it is destroyed on pop);
    - `ScreenStack& push(Widget& screen);` (pushes an existing child, adding it if it is elsewhere in this window; it is hidden, not destroyed, on pop);
  - Popping:
    - `bool pop();` (false at depth ≤ 1);
    - `void popTo(Widget& screen);`
  - Inspecting:
    - `Widget* top() const;`
    - `std::size_t depth() const;`
  - Options:
    - `ScreenStack& setBackPops(bool on);` (default true);
    - `ScreenStack& setTransition(ScreenTransition t);`
  - Signals: `Signal<Widget&> pushed;` and `Signal<Widget&> popped;` (`popped` fires before a created screen is destroyed).
- **Layout.**
  - Every screen fills the stack. Only the top screen, plus an exiting one during a transition, is visible.
  - Screens below are hidden, keep their state, and are neither laid out nor painted.
- **Focus.**
  - A pushed screen that has no group gets `FocusGroup{}` (remembering), so memory lives on the screen.
  - Push records nothing extra; the outgoing screen's group already remembers its focus.
  - Push and pop focus the new top through `enterFocus()`.
  - A top screen with no focusable descendant makes the stack itself focusable (`skipsTab`), so back input still reaches it.
- **Back.**
  - With `backPops` and depth > 1, the stack consumes a bubbled back input and pops. Back inputs are a gamepad B down without repeat, Escape (no modifiers, not a repeat) and `Key::Back`.
  - At depth 1 it does not consume back.
  - Popups, dialogs and drags take back first, as today, because `routeKeyboard` dismisses them before dispatch.
- **Transitions.**
  - `struct ScreenTransition { enum class Kind : std::uint8_t { Theme, Fade, Slide } kind = Kind::Theme; float seconds = 0.25f; Easing ease = Ease::OutCubic; };`
    - `Theme` plays only the screens' own appear and disappear triggers.
    - `Fade` cross-fades opacity.
    - `Slide` moves the incoming screen in from the right (`slideFrom(Edge::Right)`) with a fade, and pop mirrors it.
  - They run through 3a's Animator on transform and opacity only, so there is no relayout.
  - The exiting screen takes no pointer input or focus, and is hidden (`Transition::Immediate`) when its animation ends.
  - A push or pop during a transition finishes the running one first.

### Scaling presets and overscan (Task 7)

- **The preset type** (`include/widgetbox/scale_preset.hpp`): `struct ScalePreset { std::string name; float scale = 1; float fontScale = 1; float minTargetSize = 0; float overscan = 0; Insets safeMargin{}; };`
  - `scale` multiplies the host's `setUserScale`.
  - `fontScale` multiplies every resolved `Style::fontSize`.
  - `minTargetSize` is in layout units.
  - `overscan` is the fraction of each window dimension reserved on each edge.
  - `safeMargin` is in layout units.
  - Values are sanitised:
    - non-finite values reset to their defaults;
    - `scale` is clamped to [0.25, 8], `fontScale` to [0.5, 4], `minTargetSize` to [0, 256] and `overscan` to [0, 0.2];
    - negative margins become 0.
- **Built-in presets** (`namespace wb::presets`):

  | preset | scale | fontScale | minTargetSize | overscan | safeMargin |
  |---|---|---|---|---|---|
  | `desktop()` | 1 | 1 | 0 | 0 | 0 |
  | `tv()` | 1.5 | 1.25 | 48 | 0.05 | 0 |
  | `handheld()` | 1.25 | 1.1 | 40 | 0 | 8 |
  | `phone()` | 1 | 1 | 48 | 0 | 8 |

  The names are `"desktop"`, `"tv"`, `"handheld"` and `"phone"`.
- **Context API:**
  - `void setScalePreset(ScalePreset p);`
  - `const ScalePreset& scalePreset() const;` (default `presets::desktop()`, the identity);
  - `Signal<> scalePresetChanged;`
  - A change bumps every window's `layoutEpoch()`, re-resolves styles without animating, and relayouts once.
  - `userScale()` now returns the host value times `scale`, clamped to [1/64, 64]. `setUserScale` keeps setting the host value, and the doc comment says so.
- **Minimum targets.** When `minTargetSize > 0`:
  - every widget whose `focusable()` is true measures at least that size on both axes;
  - `ItemView` rows and `TabBar` tabs are at least that tall;
  - nothing else changes.
- **Safe area.**
  - Each edge of `Window::contentRect()` is inset by `max(platform safe inset in layout units, overscan × layout dimension) + safeMargin`.
  - `respectSafeArea(false)` turns all of it off.
  - `safeInsets()` stays the raw platform value.
  - `Rect Window::safeRect() const;` returns the same rect even when `respectSafeArea` is false, for 3f's HUD anchors.

### Button prompts (Task 8)

- **API** (`include/widgetbox/button_prompt.hpp`), `class ButtonPrompt : public Widget`:
  - `explicit ButtonPrompt(GamepadButton button, std::string label = {});`
  - `explicit ButtonPrompt(Command& command);`
    - It shows the command's `gamepadButton()`, `shortcut()` and `plainLabel()`, and follows `changed` and `removed` through scoped connections.
  - Setters: `ButtonPrompt& setButton(std::optional<GamepadButton> b);`, `ButtonPrompt& setKey(std::optional<Shortcut> k);` and `ButtonPrompt& setLabel(std::string text);`
  - `ButtonPrompt& setFamily(std::optional<InputFamily> f);` pins a family. Unset, the prompt follows `Context::inputFamily()`.
  - `InputFamily shownFamily() const;`
  - Its role is `Role::Image`, and its label is its accessible name.
- **What it shows:**
  - In a gamepad family: the theme's icon for (family, button), else the built-in glyph.
  - In `KeyboardMouse`: the theme's icon for the key, else a keycap (a rounded rect with the shortcut's display text).
  - In `Touch`: the theme's icon for (Touch, button), else nothing.
  - With nothing to show, the prompt and its label collapse to zero size. A family switch relayouts only the prompt's ancestors.
  - The icon's height is **1.5 ×** the resolved font size, and the label follows it after a gap of `controlPadX / 2`.
- **The built-in glyphs** are vector, drawn by the Painter as a circle or pill in `palette.surfaceRaised` with a `palette.border` rim and `palette.text` content.

  | button | Xbox / Gamepad | PlayStation | Nintendo |
  |---|---|---|---|
  | A (south) | A | cross shape | B |
  | B (east) | B | circle shape | A |
  | X (west) | X | square shape | Y |
  | Y (north) | Y | triangle shape | X |
  | shoulders | LB RB | L1 R1 | L R |
  | triggers | LT RT | L2 R2 | ZL ZR |
  | sticks | LS RS | L3 R3 | LS RS |
  | Start / Back | Menu / View | Options / Share | + / - |
  | Guide, Misc, Touchpad | Guide, Share, Pad | PS, Mic, Pad | Home, Capture, Pad |
  | D-pad | a cross with the pressed arm filled | same | same |

  Pills hold text; circles hold a letter or shape. `GamepadButton` names are positions, and the activate and back built-ins stay A (south) and B (east) in every family. The guide says so.
- **Theme icons** (`theme.hpp`):
  - `Theme& setPromptIcon(InputFamily f, GamepadButton b, NineSlice icon);`
  - `Theme& setPromptIcon(Key k, NineSlice icon);` (KeyboardMouse)
  - `const NineSlice* promptIcon(InputFamily f, GamepadButton b) const;` and `const NineSlice* promptIcon(Key k) const;`
  - `assign` copies the table, so hot reload works.
  - A ButtonPrompt reads the icon from the theme in scope (`Widget::setTheme`, then the Context's). Icons are drawn with the 3d paint helpers (`paintMark`), tinted by the prompt's `markTint`.
- **Theme files** (`theme_parse.cpp`):
  - The syntax is `@prompts <family> { <control>: <skin value>; … }`.
  - Family names: `keyboard`, `touch`, `xbox`, `playstation`, `nintendo`, `gamepad`.
  - Control names: `a b x y dpad-up dpad-down dpad-left dpad-right start back left-shoulder right-shoulder left-stick right-stick guide misc touchpad left-trigger right-trigger`. In `keyboard`, the names are `Shortcut` key names, matched case-insensitively.
  - Values are anything a `mark` accepts (`image()`, `image-set()`, SVG, `texture()`, with `frames()`).
  - An unknown family or control is the Error `unknown prompt family '<x>'` or `unknown prompt control '<x>'` at its line. The rest of the block still applies.

### Touch controls (Task 9)

- **The header:** `include/widgetbox/touch_controls.hpp`.
- **The stick:** `class VirtualStick : public Widget`.
  - Behaviour:
    - `enum class Mode : std::uint8_t { Fixed, Floating };`
    - `VirtualStick& setMode(Mode m);` (default Floating)
    - `setRadius(float r)` (default **64** layout units, clamped to [8, 512])
    - `setDeadZone(float d)` (default **0.15**, clamped to [0, 0.9])
  - Virtual stick output: `enum class GamepadStick : std::uint8_t { Left, Right };` and `VirtualStick& setGamepadStick(std::optional<GamepadStick> s);`
  - State: `Vec2 value() const;` and `bool active() const;`
  - Signals: `Signal<Vec2> moved;` and `Signal<> released;`
  - Its style parts are `{"base", "knob"}`. They draw through `paintSkinOrFill`; with no skin, they are circles in `palette.surface` at 60% alpha and `palette.primary`.
  - A touch Down inside its bounds captures that pointer:
    - Floating puts the base under the finger, clamped so the base circle stays inside the bounds.
    - Fixed keeps the base at the bounds' centre.
  - The value is the finger's offset over the radius, kept inside the unit disc. A magnitude below the dead zone gives 0; above it, the magnitude is rescaled to `(m - d) / (1 - d)`.
  - `moved` fires once per update in which the value changed.
  - Up, Cancel, hiding, removal, losing the capture, or a switch to a non-Touch family sets 0, emits `moved(0)` and then `released`, exactly once.
  - A second pointer is ignored while the stick is active.
  - With a gamepad stick set, value changes queue `GamepadAxisEvent`s (`X`, `Y`) with `kVirtualGamepadId`, and release queues zeros.
  - Mouse pointers are ignored unless `setAcceptsMouse(true)` is set, for desktop testing.
- **The button:** `class TouchButton : public Widget`.
  - `explicit TouchButton(std::string label = {});`
  - `TouchButton& setGamepadButton(std::optional<GamepadButton> b);`
  - `TouchButton& setHold(double seconds);` (default **0.5**; 0 disables)
  - `TouchButton& setRepeat(double delay, double interval);` (default off; the interval is clamped to ≥ 1/240 s)
  - State and signals: `bool down() const;` and `Signal<> pressed, released, held, repeated;`
  - A touch Down inside it presses. It stays pressed while the finger slides off, until Up or Cancel.
  - Each touch button takes its own pointer, so any number work at once.
  - Hold and repeat are polled from `Context::time()` through a Context-owned list of held controls, whose capacity is kept.
  - With a gamepad button set, press and release queue `GamepadEvent`s with `kVirtualGamepadId`.
  - Its skin and label paint like a Button's, through the paint helpers, and the `Pressed` state is set while it is down.
- **The container:** `class TouchControls : public Canvas`.
  - Its children are placed by anchors and offsets inside `Window::safeRect()`.
  - Empty space passes the pointer through.
  - It is visible only while `inputFamily() == Touch`, unless `setAlwaysVisible(true)` is set. A switch away releases every held control first.
- **Same-update delivery:** virtual events go through `queueEvent` and arrive in the same update (Decisions "Gamepad state").

### Staging and scope

- **Not in 3e:**
  - right-stick scrolling;
  - per-preset rules inside theme files;
  - gestures and long press (Layer 4);
  - a second focus cursor (a non-goal);
  - world-UI focus entry (3f);
  - HUD anchoring helpers beyond `safeRect()` (3f).
- These go in the notes' "From Layer 3e / Open" list.

---

### Task 1: Gamepad axes, devices and types in the core events and the SDL3 platform

**Files:**
- Create: `tests/core/test_gamepad_input.cpp`
- Modify:
  - `include/widgetbox/event.hpp`, `include/widgetbox/context.hpp`, `src/core/input.cpp` (device queue, axis routing);
  - every exhaustive `std::visit` over `Event`;
  - `include/widgetbox/sdl3.hpp`, `src/sdl3/events.cpp`, `src/sdl3/platform.cpp`, `tests/sdl3/test_events.cpp`, `tests/sdl3/test_platform.cpp`;
  - `tests/CMakeLists.txt`.

**Interfaces:**
- Produces everything in Decisions "Events and devices". Tasks 2, 3 and 9 rely on `GamepadAxisEvent`, `kVirtualGamepadId`, `gamepads()` and `queueGamepadDevice`.

- [ ] **Step 1: Write the failing tests.**
  - `test_gamepad_input.cpp`:
    - "a device event registers a pad with its type and name and removal forgets it": `gamepads()` order, the signals, an "added" twice updating, and a "removed" for an unknown id ignored.
    - "a device event is routed in queue order with the pad's buttons": added, then A down, then removed, all in one update. The A sees the pad in `gamepads()`.
    - "axis events reach the focused widget and bubble while unhandled".
    - "axis values are clamped and NaN becomes zero": 2 gives 1, -3 gives -1, a trigger at -0.5 gives 0, NaN gives 0.
    - "kVirtualGamepadId never appears in gamepads()".
  - `test_events.cpp`:
    - "stick and trigger axes are normalised for lookup(0)": 32767 gives 1, -32768 gives -1, a trigger at 16384 gives about 0.5.
    - "stick clicks, guide, misc and touchpad buttons are mapped".
  - `test_platform.cpp`:
    - "gamepadTypeFromSdl maps the families": every row of the table, with `UNKNOWN` giving Generic.
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build-ci-default` fails to compile.
- [ ] **Step 3: Implement** per Decisions "Events and devices". The report lists every `std::visit` touched.
- [ ] **Step 4: Run them to verify they pass.** Run `build-ci-default/tests/widgetbox_core_tests -sf="*test_gamepad_input.cpp"`, the sdl3 tests, then the whole `default` and `nocode` jobs.
- [ ] **Step 5: Commit.** `feat(input): gamepad axes, devices and types from any host`

---

### Task 2: The input family

**Files:**
- Create: `tests/core/test_input_family.cpp`
- Modify: `include/widgetbox/event.hpp` (`InputFamily`), `include/widgetbox/context.hpp`, `src/core/input.cpp`, `src/sdl3/app.cpp`, `include/widgetbox/app.hpp` (doc), `tests/CMakeLists.txt`

**Interfaces:**
- Consumes: Task 1's events and `gamepads()`.
- Produces: `InputFamily`, `inputFamily()`, `setInputFamily()` and `inputFamilyChanged`. Tasks 8 and 9 follow them.

- [ ] **Step 1: Write the failing tests** (`test_input_family.cpp`):
  - "the family starts as KeyboardMouse and setInputFamily changes it once": the signal fires once, and the same value again is silent.
  - "a pad's button switches to its type's family and an unknown pad to Gamepad": PlayStation, Nintendo and an unregistered id.
  - "stick drift below the dead zone never switches": 0.3 on LeftX for 100 updates, then 0.5 switches.
  - "a touch Down switches to Touch and touch moves without Down do not".
  - "mouse jitter under 8 units keeps a pad family and 8 units of travel switches": three moves of 3 units switch on the third.
  - "keys from a soft keyboard while a text field is focused keep the Touch family" (Review Focus 1).
  - "Back and text input never switch the family" (Review Focus 1).
  - "virtual pad events never switch the family".
  - "a family change redraws every window".
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement** per Decisions "Input families", including App's Touch start on mobile.
- [ ] **Step 4: Run them to verify they pass.** Run the file, then the `default` job.
- [ ] **Step 5: Commit.** `feat(input): last-used input family with dead zones`

---

### Task 3: Stick and trigger synthesis, D-pad repeat and same-update delivery

**Files:**
- Create: `src/core/gamepad_state.hpp`, `src/core/gamepad_state.cpp`, `tests/core/test_gamepad_repeat.cpp`
- Modify:
  - `include/widgetbox/context.hpp` (`setNavRepeat`, update order), `src/core/context.cpp`, `src/core/input.cpp` (draining);
  - `src/core/focus.cpp`, `src/core/dialog.cpp`, `src/core/popup.cpp`, `src/core/drag_drop.cpp`, `src/core/menu.cpp`, `src/core/toolbar.cpp`, `src/core/item_view.cpp` (ignore `repeat` on press actions);
  - `CMakeLists.txt`, `tests/CMakeLists.txt`.

**Interfaces:**
- Consumes: Task 1's axis events and device removal.
- Produces:
  - D-pad `GamepadEvent`s from the left stick;
  - trigger buttons;
  - `repeat = true` events;
  - `setNavRepeat`;
  - same-update draining, which Task 9 relies on.

- [ ] **Step 1: Write the failing tests** (`test_gamepad_repeat.cpp`):
  - "the left stick moves focus once per crossing with hysteresis": a 3x3 grid. LeftX at 0.6 moves right once; 0.4 does nothing more; 0.3 then 0.6 moves again.
  - "the dominant axis wins on a diagonal": (0.6, 0.7) moves down.
  - "triggers press at 0.5 and release below 0.35": the trigger events are recorded.
  - "a held D-pad repeats after 0.4 s and then every 0.1 s": updates of 0.05 s. The repeat count at t = 0.39 is 0, at 0.41 is 1, and at 0.71 is 4.
  - "a stick held past the threshold repeats like the D-pad" (Review Focus 3).
  - "a large dt yields one repeat per update" (Review Focus 3): one update of 10 s gives exactly 1.
  - "unplugging a pad releases its held directions and stops the repeat" (Review Focus 3).
  - "removing the focused widget during a repeat stops nothing else and crashes nothing" (ASan).
  - "setNavRepeat with a zero delay disables repeat".
  - "A and B repeats never activate, reject or dismiss": a Dialog and a Button.
  - "an event queued while routing is routed in the same update".
  - "the right stick never navigates".
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement** per Decisions "Gamepad state".
- [ ] **Step 4: Run them to verify they pass.** Run the file, `test_focus.cpp`, `test_dialog.cpp`, then the `default` and `tsan` jobs.
- [ ] **Step 5: Commit.** `feat(input): stick and trigger synthesis, D-pad repeat`

---

### Task 4: Focus neighbours, focus groups and focus memory

**Files:**
- Create: `src/core/focus_nav.hpp`, `src/core/focus_nav.cpp`, `tests/core/test_focus_map.cpp`
- Modify: `include/widgetbox/widget.hpp`, `src/core/widget.cpp`, `include/widgetbox/context.hpp` (private Window helpers), `src/core/focus.cpp` (`navigateSpatial`, `setFocus` records memory), `CMakeLists.txt`, `tests/CMakeLists.txt`

**Interfaces:**
- Produces: `NavDirection`, `FocusWrap`, `FocusGroup`, `setFocusNeighbor`, `blockFocus`, `setFocusGroup`, `focusGroup()` and `enterFocus()`. Tasks 5 and 6 rely on `enterFocus()` and `FocusGroup`.

- [ ] **Step 1: Write the failing tests** (`test_focus_map.cpp`):
  - "a neighbour overrides the spatial guess": in a 2x2 grid, right from top-left goes to bottom-right.
  - "blockFocus stays put and consumes the move".
  - "a neighbour that is hidden, disabled or destroyed falls back to the spatial guess" (Review Focus 2).
  - "a neighbour that is a container enters it through enterFocus".
  - "Stop keeps focus at a group's edge and Escape leaves it": a column of three inside a group, then a button outside it.
  - "Wrap goes to the far end of the same row": a row of four; right from the last gives the first. A 2x3 grid with horizontal Wrap keeps the row.
  - "a group's own neighbour applies when its search finds nothing".
  - "entering a remembering group returns to its last focused widget": with two columns, the left column's memory holds across trips right and back.
  - "remember false always enters at the spatial winner".
  - "a remembered widget that was destroyed is forgotten and entering the group focuses its first" (Review Focus 2).
  - "a modal dialog confines neighbours and memory to its region" (Review Focus 2).
  - "Tab ignores groups and neighbours".
  - "enterFocus focuses the widget itself, then memory, then the first Tab stop, and returns false on an empty subtree".
  - "widgets without focus settings allocate nothing extra": the Widget size grows by one pointer only (a `static_assert` in the test).
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement** per Decisions "Navigation".
- [ ] **Step 4: Run them to verify they pass.** Run the file and `test_focus.cpp` (unchanged and green), then the `default` job.
- [ ] **Step 5: Commit.** `feat(focus): focus neighbours, groups with wrap rules, and focus memory`

---

### Task 5: Gamepad bindings to commands, and shoulder buttons switching tabs

**Files:**
- Create: `tests/core/test_gamepad_commands.cpp`
- Modify: `include/widgetbox/command.hpp`, `src/core/command.cpp`, `src/core/focus.cpp` (routing), `include/widgetbox/tab_bar.hpp`, `src/core/tab_bar.cpp`, `tests/core/test_tab_bar.cpp`, `tests/CMakeLists.txt`

**Interfaces:**
- Consumes: Task 3's repeat flag and trigger buttons; Task 4's `enterFocus()`.
- Produces: `Command::setGamepadButton`, `gamepadButton()`, `CommandRegistry::bindButton`, `commandsForButton` and `TabView::setShoulderSwitching`. Task 8's `ButtonPrompt(Command&)` reads `gamepadButton()`.

- [ ] **Step 1: Write the failing tests.**
  - `test_gamepad_commands.cpp`:
    - "Start bound in the application scope triggers with nothing focused";
    - "a widget-scope button binding wins over a window-scope one";
    - "the focused widget consuming the button stops the binding";
    - "A activates the focused button before any binding on A and the binding runs when nothing is focused";
    - "a trigger bound to a command fires once per press";
    - "only autoRepeat commands see D-pad repeats";
    - "a disabled command does not consume the button";
    - "a binding disconnects with its KeyBinding".
  - `test_tab_bar.cpp`:
    - "shoulder buttons switch a TabView's pages and wrap";
    - "the new page's remembered widget takes focus";
    - "nested TabViews: the innermost switches";
    - "setShoulderSwitching(false) lets shoulders bubble";
    - "a focused bare TabBar takes shoulders like arrows".
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement** per Decisions "Bindings and tabs".
- [ ] **Step 4: Run them to verify they pass.** Run both files, `test_command.cpp`, then the `default` job.
- [ ] **Step 5: Commit.** `feat(input): gamepad bindings for commands, shoulder tab switching`

---

### Task 6: The screen stack

**Files:**
- Create: `include/widgetbox/screen_stack.hpp`, `src/core/screen_stack.cpp`, `tests/core/test_screen_stack.cpp`
- Modify: `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`, `tests/CMakeLists.txt`

**Interfaces:**
- Consumes: Task 4's `FocusGroup` and `enterFocus()`; 3a's `Animator` and `AnimationBuilder` (`slideFrom`, `fade`, `onFinish`).
- Produces: `ScreenStack` and `ScreenTransition`, which Task 10's example uses.

- [ ] **Step 1: Write the failing tests** (`test_screen_stack.cpp`):
  - "push shows the new top, hides the one below and focuses its first";
  - "pop restores the focus the screen had": main menu at item 3, push settings, B pops, item 3 is focused;
  - "a created screen is destroyed on pop and an existing one is hidden";
  - "back on the bottom screen is not consumed" (Review Focus 5): `backRequested` fires for `Key::Back`, and an application binding on B fires;
  - "a dialog over the top screen takes B before the stack";
  - "a screen whose remembered widget was removed focuses its first on pop" (Review Focus 2);
  - "a screen with nothing focusable still pops on B";
  - "Slide and Fade animate without relayout and hide the exiting screen at the end": `CountingLeaf` arrange counts over the transition grow only on the screens involved, not on a sibling panel (§8);
  - "two pops inside one transition settle on the right screen" (Review Focus 5);
  - "a push during a pop's transition finishes the pop first" (Review Focus 5);
  - "the exiting screen takes no pointer input";
  - "popTo pops every screen above the target".
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement** per Decisions "The screen stack".
- [ ] **Step 4: Run them to verify they pass.** Run the file, then the `default` job.
- [ ] **Step 5: Commit.** `feat(nav): screen stack with focus memory, back and transitions`

---

### Task 7: Scaling presets, minimum targets and overscan

**Files:**
- Create: `include/widgetbox/scale_preset.hpp`, `src/core/scale_preset.cpp`, `tests/core/test_scale_presets.cpp`
- Modify:
  - `include/widgetbox/context.hpp`, `src/core/context.cpp`;
  - `src/core/layout.cpp` or the measure wrapper in `src/core/widget.cpp` (minimum targets);
  - `src/core/widget_visual.cpp` or wherever `Style` is resolved (`fontScale`);
  - `src/core/item_view.cpp`, `src/core/tab_bar.cpp`;
  - `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`, `tests/CMakeLists.txt`.

**Interfaces:**
- Produces: `ScalePreset`, `presets::*`, `setScalePreset`, `scalePreset()`, `scalePresetChanged` and `Window::safeRect()`. Task 9's `TouchControls` uses `safeRect()`, and 3f's anchors will too.

- [ ] **Step 1: Write the failing tests** (`test_scale_presets.cpp`):
  - "the default preset is desktop and changes nothing": a reference screen's layout and draw data match with and without `setScalePreset(presets::desktop())`.
  - "the built-in presets carry the table's values".
  - "preset values are sanitised": NaN, negatives, and scale 100 gives 8.
  - "userScale is the host scale times the preset scale": host 2 and tv gives 3; `setUserScale` afterwards keeps the product.
  - "fontScale scales resolved font sizes and re-resolves without animating".
  - "minTargetSize grows focusable widgets and list rows only": a 20-high Button becomes 48; a Label does not change; a ListView row is at least 48.
  - "tv overscan insets the content rect by 5 percent of each dimension": a 1920 x 1080 window at scale 1.5.
  - "overscan and platform safe insets combine by max and the margin adds": a notch of 44 on top, with 5% of 720 at 36, gives 44 + margin.
  - "respectSafeArea false turns overscan and margins off but safeRect keeps them".
  - "a preset switch relayouts once and fires scalePresetChanged once".
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement** per Decisions "Scaling presets and overscan".
- [ ] **Step 4: Run them to verify they pass.** Run the file, `test_mobile.cpp` and `test_layout.cpp`, then the whole `default` job, which must be unchanged.
- [ ] **Step 5: Commit.** `feat(scale): desktop, TV, handheld and phone presets with overscan`

---

### Task 8: Button prompts

**Files:**
- Create: `include/widgetbox/button_prompt.hpp`, `src/core/button_prompt.cpp`, `src/core/prompt_glyphs.cpp`, `tests/core/test_button_prompt.cpp`
- Modify:
  - `include/widgetbox/theme.hpp`, `src/core/theme.cpp` (the icon table);
  - `src/core/theme_parse.cpp`, `tests/core/test_theme_skins.cpp` (`@prompts`);
  - `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`, `tests/CMakeLists.txt`.

**Interfaces:**
- Consumes: Task 2's family; Task 5's `Command::gamepadButton()`; 3d's `paintMark` and texture names.
- Produces: `ButtonPrompt` and the `Theme` prompt-icon table. Task 9's `TouchButton` may show a prompt icon, and Task 10 uses both.

- [ ] **Step 1: Write the failing tests.**
  - `test_button_prompt.cpp`:
    - "a prompt follows the family live": the draw data changes on a family switch, with one relayout of its ancestors only.
    - "setFamily pins the family".
    - "a theme icon wins over the built-in glyph".
    - "PlayStation draws shapes and Nintendo swaps the face labels": the draw data has the cross shape's path for A, and `B` text for Nintendo south.
    - "KeyboardMouse shows a keycap with the shortcut text and nothing without a key".
    - "Touch shows only a theme icon and otherwise collapses".
    - "a Command prompt follows the command's button and label and goes blank when it is removed".
    - "a prompt is crisp: glyph edges are vector at 1x, 1.5x, 2x and 3x": no texture is used for built-in glyphs (draw data check).
  - `test_theme_skins.cpp`:
    - "@prompts fills the theme's icon table for every family";
    - "an unknown prompt family or control is an error at its line and the rest still applies";
    - "keyboard prompt names match case-insensitively";
    - "hot reload replaces the prompt icons".
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement** per Decisions "Button prompts".
- [ ] **Step 4: Run them to verify they pass.** Run both files, then the `default` job.
- [ ] **Step 5: Commit.** `feat(prompts): button prompts per device family with theme icons`

---

### Task 9: Touch controls

**Files:**
- Create: `include/widgetbox/touch_controls.hpp`, `src/core/touch_controls.cpp`, `tests/core/test_touch_controls.cpp`
- Modify: `include/widgetbox/context.hpp` (the held-controls list, private), `src/core/context.cpp`, `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`, `tests/CMakeLists.txt`

**Interfaces:**
- Consumes:
  - Task 1's `kVirtualGamepadId` and axis events;
  - Task 2's family;
  - Task 3's same-update delivery;
  - Task 7's `safeRect()`;
  - 3d's `paintSkinOrFill`.
- Produces: `VirtualStick`, `GamepadStick`, `TouchButton` and `TouchControls`.

- [ ] **Step 1: Write the failing tests** (`test_touch_controls.cpp`):
  - "a floating stick centres under the finger and reports the offset over its radius": Down at (100, 400), Move to (132, 400), radius 64; with the dead-zone rescale, the value is ((0.5 - 0.15) / 0.85, 0).
  - "a fixed stick keeps its base at the centre".
  - "values inside the dead zone are zero and the value is clamped to the unit disc".
  - "moved fires once per update that changes the value".
  - "Cancel, hiding and removal release the stick once and zero its virtual axes" (Review Focus 4).
  - "a second finger cannot steal an active stick but presses a button at once" (Review Focus 4).
  - "a family switch releases every held touch control" (Review Focus 4).
  - "a touch button stays down when the finger slides off and releases on Up".
  - "hold fires once after 0.5 s and repeat fires on its interval".
  - "a touch button with a gamepad button triggers a binding in the same update".
  - "a virtual stick navigates menus through the synthesised D-pad".
  - "TouchControls shows only for Touch and lays out inside the safe rect".
  - "empty space in TouchControls passes the pointer through".
  - "the mouse is ignored unless setAcceptsMouse is on".
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement** per Decisions "Touch controls".
- [ ] **Step 4: Run them to verify they pass.** Run the file, then the `default` and `tsan` jobs.
- [ ] **Step 5: Commit.** `feat(touch): virtual stick, touch buttons and auto-hiding touch controls`

---

### Task 10: Allocation, GPU crispness and parity, the example

**Files:**
- Create:
  - `tests/alloc/test_alloc_game_input.cpp`;
  - `tests/sdl3/gpu/test_gpu_game_input.cpp`;
  - `examples/game_menu/main.cpp`. It has:
    - a main menu, settings and a touch demo on a `ScreenStack` with `Slide`;
    - settings as a `TabView` with shoulder switching and a preset picker (Desktop, TV, Handheld, Phone);
    - a prompt bar ("A Select", "B Back", "LB/RB Tabs");
    - a `TouchControls` layer with a stick and two buttons.
  - It runs through `wb::App`. `--vulkan` uses `wb::vulkan::Presenter`, and `--frames N --exit` gives a smoke run, as in `skin_gallery`.
- Modify: `tests/vulkan/gpu/parity_scenes.hpp`, `tests/vulkan/gpu/test_vk_skin_parity.cpp` (or a new `test_vk_game_input_parity.cpp`), `tests/CMakeLists.txt`, `examples/CMakeLists.txt`

**Interfaces:**
- Consumes everything from Tasks 1 to 9.

- [ ] **Step 1: Write the failing tests.**
  - Allocation:
    - "a steady frame with a held D-pad repeat allocates nothing";
    - "a steady frame dragging a virtual stick with a virtual pad allocates nothing";
    - "a steady frame holding a repeating touch button allocates nothing";
    - "painting a bar of eight prompts allocates nothing".
    - Growth is excluded by the warm-up frames, per 3a's convention.
  - GPU: "prompt glyphs and touch controls match the plain drawing at 1x, 1.5x, 2x and 3x", on both renderers.
  - Parity: a `parity_scenes` entry of each family's prompts plus a stick, within 1 per channel.
  - The example's smoke test is registered like `skin_gallery`'s.
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement** the tests and the example. Fix any allocation they find in Tasks 3, 8 or 9.
- [ ] **Step 4: Run them to verify they pass.** Run the `default`, `shaders` and `lavapipe` (RADV) jobs.
- [ ] **Step 5: Commit.** `test(input): allocation, crispness and parity for prompts and touch controls; game menu example`

---

### Task 11: Mobile probes, the guides and full verification

**Files:**
- Create: `docs/guides/game-input.md`
- Modify:
  - `tests/mobile/smoke_app.cpp`, `tests/mobile/run_desktop_smoke.cmake`, `tools/mobile/android_smoke.sh`;
  - `docs/guides/mobile.md`, `docs/guides/theming.md`, `docs/guides/skinning.md`;
  - `README.md`, `docs/superpowers/notes/2026-10-21-layer1a-followups.md`.
  - The guide and doc changes:
    - `mobile.md`: touch controls, the Touch start family, presets and the safe rect;
    - `theming.md`: `@prompts`;
    - `skinning.md`: the new parts (`VirtualStick::base`, `::knob`, and `TouchButton`);
    - `README.md`: the feature list.
  - The notes get a "From Layer 3e" section: "Done", "Rulings in force", and "Open" (Decisions "Staging and scope").

- [ ] **Step 1: Write the failing smoke checks.** The smoke app:
  - injects a touch Down and Move on a `VirtualStick` and logs `WB_SMOKE touch-stick ok value=<x>,<y>` (two decimals, `%.2f`);
  - logs `WB_SMOKE input-family=<name>`, which must be `touch` on Android;
  - logs `WB_SMOKE prompt ok` when a `ButtonPrompt`'s glyph is in the draw data.
  - `run_desktop_smoke.cmake` requires the stick and prompt lines (its family is `keyboard-mouse`), and `android_smoke.sh` requires all three with `input-family=touch`.
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement** the probes and the guides. `game-input.md` covers:
  - the event API for custom hosts (axes, devices, the virtual pad);
  - input families and their dead zones;
  - stick navigation and repeat;
  - neighbours, groups, wrap and memory;
  - bindings;
  - tabs;
  - the screen stack and its back rule;
  - prompts (the glyph table, positional names, `@prompts`);
  - presets and overscan;
  - touch controls;
  - the performance budget.
- [ ] **Step 4: Run full verification.** Log each run, and check `echo $?` 0, 0 `runtime error` and 0 TSan warnings.
  - the `default`, `shaders`, `nocode`, `tsan` and `libcxx` jobs, plus gcc-15 (`-DCC=gcc-15 -DCXX=g++-15 -DBUILD_DIR=build-ci-gcc15`);
  - the `lavapipe` job on RADV;
  - the `android` job.
  - MSVC, MinGW, macOS and iOS are CI-only. They run after the stage merge, and the merge is not reported finished until the next full CI run is green.
- [ ] **Step 5: Commit.** `docs(input): game input guide, mobile probes`

## Revision log

- 2026-11-26: first draft.
