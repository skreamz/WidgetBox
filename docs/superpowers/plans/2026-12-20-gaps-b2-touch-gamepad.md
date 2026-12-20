# Gap batch 2 (touch and gamepad) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Gaps 15 and 25: sliding, analog and hit-slop touch controls, a stick axis lock, the active pad, rumble, players with per-player focus, and button remapping.

**Architecture:** Options on TouchButton, VirtualStick and Widget; pad features on Context and GamepadState; one new PlatformBackend virtual for rumble and one for the player LED; a capture hook at the top of event routing; one new widget, BindingButton.

**Tech Stack:** C++23, SDL3, doctest, CMake/ninja.

**Spec:** docs/superpowers/specs/2026-12-20-gaps-b2-touch-gamepad-design.md

## Global Constraints

- Additive only: every existing behaviour stays the default (Slide::Keep, no analog, StickAxes::Both, zero hit slop, no players, no capture).
- Headers document every public name (the docs check must pass); the style follows the neighbouring comments.
- No test may reach the real session or accessibility D-Bus; tests use the existing fake backends.
- CI traps: no implicit int-to-float conversions; no `std::map::at` with a string_view key; no `%zu` in SDL_Log; no range-for over a member of a temporary; watch -Wshadow from new member names.
- Each control releases exactly once per press, in every path the touch_controls.hpp header lists.

## Review Focus

1. A Transfer target that is hidden, disabled or removed during the slide: no press lands on it, and the source still releases exactly once.
2. Analog values when the finger leaves the bounds, or a NaN coordinate: clamped, never NaN.
3. Hit slop on a hidden, disabled, input-excluded or hit-test-invisible widget never hits; two overlapping slops pick the nearest bounds.
4. A capture callback that starts another capture, or a window destroyed during a capture: one callback per capture, never after destruction.
5. A player-scope widget removed while it holds that player's focus, a player reassigned to another pad, and two scopes for one player (the first in tree order wins).

---

### Task 1: TouchButton slide modes

**Files:** include/widgetbox/touch_controls.hpp, src/core/touch_controls.cpp, tests/core/test_touch_controls.cpp (or a new test_touch_slide.cpp)

**Interfaces — Produces:** `enum class Slide : std::uint8_t { Keep, Release, Transfer };` nested in TouchButton; `TouchButton& setSlide(Slide)`, `Slide slide() const`.

- [ ] Tests first (watch them fail):
  - Keep: a slide off and back keeps it down (today's case still passes).
  - Release: the first Move outside the bounds emits released once; a move back doesn't re-press.
  - Transfer: GAS down, slide onto BRAKE (both Transfer, same TouchControls) gives GAS released, then BRAKE pressed; capture is now BRAKE's; the Up releases BRAKE only. Each fires its virtual-pad down and up.
  - Transfer onto empty space keeps GAS down, and a later slide onto BRAKE still transfers.
  - No transfer onto a Keep or Release button, a button already down, a button in another TouchControls, or a hidden or disabled one (Review Focus 1).
  - Every release path (Up, Cancel, hide, remove, family switch) after a transfer releases the current holder exactly once.
- [ ] Implement, with the hand-over through the window's capture (Context::capturePointer's move logic or an equivalent internal call); held and repeat timing restart on the new button.
- [ ] Build, run the touch tests, commit `feat(touch): TouchButton slide modes`.

### Task 2: Analog TouchButton

**Files:** same header and source, tests.

**Interfaces — Produces:** `struct Analog { Axis axis = Axis::Vertical; bool invert = false; float deadZone = 0.05f; };` nested in TouchButton; `setAnalog(std::optional<Analog>)`, `analog()`, `float value() const`, `Signal<float> valueChanged`, `setGamepadAxis(std::optional<GamepadAxis>)`, `gamepadAxis()`.

- [ ] Tests first:
  - Vertical: a press at the top quarter gives about 0.25, and a move to the bottom gives 1.
  - invert flips the value.
  - A value below deadZone reads 0; above it, the value is rescaled to (v - d) / (1 - d), as VirtualStick does.
  - valueChanged fires once per update, not per Move.
  - Outside the bounds the value clamps (Review Focus 2); a NaN position keeps the last value.
  - With setGamepadAxis(RightTrigger), GamepadAxisEvent{RightTrigger, v, kVirtualGamepadId} arrives in the same update, and 0 on release.
  - Not analog: value() is 1 while down, 0 otherwise.
  - Analog combined with Transfer: the new button's value starts from the finger position.
- [ ] Implement it in the touch poll beside the stick's.
- [ ] Commit `feat(touch): analog TouchButton`.

### Task 3: VirtualStick axis lock

**Interfaces — Produces:** `enum class StickAxes : std::uint8_t { Both, Horizontal, Vertical };` at namespace level next to GamepadStick; `VirtualStick& setAxes(StickAxes)`, `StickAxes axes() const`.

- [ ] Tests first:
  - Horizontal: y is always 0, and x is the dead-zoned x on its own (a finger straight up gives {0,0}).
  - The virtual pad gets the Y axis at 0.
  - Vertical is the mirror of Horizontal.
  - Both behaves as today.
- [ ] Implement; the knob is drawn at the locked value.
- [ ] Commit `feat(touch): VirtualStick axis lock`.

### Task 4: Widget::setHitSlop

**Files:** include/widgetbox/widget.hpp, src/core/widget.cpp, and the hit test (Context::hitTest in src/core/input.cpp or nearby); tests/core/test_widget_hit_slop.cpp.

**Interfaces — Produces:** `Widget& setHitSlop(Insets)`, `Insets hitSlop() const`.

- [ ] Tests first:
  - A press 6 units outside a button with slop 10 hits it; at 12 units it doesn't.
  - A point inside a sibling's real bounds goes to the sibling, even inside the first widget's slop.
  - Two slops overlapping: the nearest bounds wins, and a tie goes to the topmost.
  - Hidden, disabled, inputExcluded or hitTestVisible(false) owners never hit (Review Focus 3).
  - Hover uses the same rule.
  - Negative and NaN insets count as 0.
  - The `skip` argument of hitTest is respected.
- [ ] Implement:
  - The normal hit test runs first. When the result is the window root or a widget with slop-owning descendants, search those descendants for slop hits.
  - Keep it cheap: a per-window count of slop owners, and when it is 0 nothing changes.
- [ ] Commit `feat(core): Widget::setHitSlop`.

### Task 5: Active pad and rumble

**Files:** include/widgetbox/context.hpp, src/core/gamepad_state.cpp, src/core/context.cpp, include/widgetbox/backend.hpp, src/sdl3/ (the backend), tests/core/test_gamepad_input.cpp or a new test file.

**Interfaces — Produces:**
- `std::optional<int> Context::activeGamepad() const`, `Signal<int> activeGamepadChanged`.
- `bool Context::rumble(int gamepadId, float low, float high, double seconds)`.
- `virtual bool PlatformBackend::rumbleGamepad(int id, float low, float high, std::uint32_t ms) { return false; }`.

- [ ] Tests first, using the fake backend that records calls:
  - A button down from pad 3 makes activeGamepad() == 3, with the signal emitted once; a repeat or button up doesn't change it.
  - A stick at 0.5 or more changes it; at 0.3 it doesn't.
  - The virtual pad never becomes active.
  - Disconnecting the active pad resets it to nullopt (the signal isn't emitted for nullopt; document that).
  - rumble clamps strengths to [0,1] and seconds to [0,10] (NaN counts as 0) and converts to ms. It returns false for an unknown id, the virtual id, or a backend that returns false.
- [ ] Implement. SDL3: `SDL_RumbleGamepad(pad, low*0xFFFF, high*0xFFFF, ms)` on the opened SDL_Gamepad for the id, with explicit float-to-Uint16 casts.
- [ ] Commit `feat(gamepad): active pad and rumble`.

### Task 6: Players

**Interfaces — Produces:**
- `GamepadInfo::player` (int, -1 for none).
- `void Context::setGamepadPlayer(int id, int player)`; -1 clears; a player already on another pad moves to this one, and the other pad gets -1.
- `std::optional<int> Context::gamepadForPlayer(int player) const`.
- `virtual void PlatformBackend::setGamepadPlayer(int id, int player) {}`; SDL3 calls `SDL_SetGamepadPlayerIndex`.

- [ ] Tests first:
  - Assignment, reassignment moving the player, clearing.
  - gamepads() reflects the change.
  - A disconnect forgets the assignment.
  - The backend is called; the virtual pad can't take a player (no-op).
- [ ] Commit `feat(gamepad): players`.

### Task 7: Per-player focus

**Files:** widget.hpp/.cpp, context.hpp, focus.cpp, focus_nav.cpp, input.cpp (pad routing); tests/core/test_player_focus.cpp.

**Interfaces:**
- Consumes: Task 6's players.
- Produces:
  - `Widget& setPlayerScope(std::optional<int> player)` and `std::optional<int> playerScope() const`.
  - `Widget* Window::playerFocus(int player) const`.
  - `void Window::setPlayerFocus(int player, Widget*)`: the widget must be a focusable descendant of that player's scope, otherwise it is ignored.

- [ ] Tests first:
  - Two scopes (players 0 and 1) side by side: pad A (player 0) D-pad moves only inside scope 0, and pad B only inside scope 1. Each scope shows its focused widget with the Focused state; A activates that player's widget; B (back) goes to that player's scope (bubbling from its focused widget, then the scope).
  - A scope with no player focus focuses its first Tab stop on that player's first nav input.
  - Keyboard Tab and a mouse click use the window focus as today, and can enter a scope without changing its player focus.
  - Pads with no player, or whose player has no scope in the window, route as today.
  - Review Focus 5: removing the focused widget or the scope clears that player's focus; reassigning the player to another pad moves control; for duplicate scopes, the first in tree order wins.
  - The accessibility focus stays the window focus.
  - Existing focus and gamepad tests stay green.
- [ ] Implement:
  - Store player focus per window, e.g. small vector<pair<int, Widget*>>, cleared in the same places focused_ is cleared on removal and moves.
  - The Focused state for a player-focused widget is set and cleared like the window focus. A widget focused both ways keeps the state until both go.
  - Document how focusWithinChanged behaves; the simplest choice is that it follows the window focus only.
- [ ] Commit `feat(gamepad): per-player focus scopes`.

### Task 8: Remapping

**Files:** a new include/widgetbox/input_capture.hpp (or context.hpp), src/core/input_capture.cpp, a new include/widgetbox/binding_button.hpp with src/core/binding_button.cpp, event.hpp (names), tests.

**Interfaces — Produces:**
- `struct StickDirection { GamepadStick stick; Direction dir; };` (reuse an existing direction enum if there is one).
- `struct CapturedInput { std::variant<std::monostate, GamepadButton, StickDirection, GamepadAxis, Key> input; int gamepadId = 0; bool cancelled() const; };`: monostate means cancelled or timed out.
- `struct InputCaptureOptions { bool sticks = false; bool triggers = true; bool keys = false; bool backCancels = true; double timeoutSeconds = 0; };`
- `void Context::captureNextInput(InputCaptureOptions, std::function<void(const CapturedInput&)>)`, `void Context::cancelInputCapture()`, `bool Context::capturingInput() const`.
- `std::string_view toString(GamepadButton)`, `std::optional<GamepadButton> parseGamepadButton(std::string_view)`: case-insensitive, with the names the shortcut grammar and ButtonPrompt use.
- `class BindingButton : public Widget`: constructed with a `std::optional<GamepadButton>`; `setBinding`, `binding()`; `Signal<CapturedInput> captured`. It shows a ButtonPrompt-style glyph for the active family, and "Press a button…" while capturing. Activation (click, A, Enter) starts the capture; the result goes to `captured` and setBinding is not applied automatically.

- [ ] Tests first:
  - The next pad button down is captured before routing: no widget, binding or command sees it, and the matching up is swallowed too.
  - Back cancels when backCancels is set; otherwise Back is captured.
  - Escape cancels when keys is off.
  - The timeout fires a cancelled result.
  - Sticks and triggers are taken only when enabled, past 0.5.
  - A second capture replaces the first, which gets a cancelled result.
  - A callback that starts a new capture works (Review Focus 4).
  - Destroying the Context or window drops the capture with no callback after destruction.
  - Every GamepadButton round-trips through toString and parse; unknown names give nullopt.
  - BindingButton: activation, the captured signal, the glyph changing with the family.
- [ ] Commit `feat(gamepad): input capture and BindingButton`.

### Task 9: Examples and docs

**Files:** examples/game_ui (the settings screen, the HUD touch controls and the stick), README.md, docs/guides/game-input (or the relevant guide).

- [ ] game_ui:
  - settings: the read-only binding rows become BindingButtons that rebind the GameUi commands, persisted wherever game_ui keeps its settings.
  - HUD: the pedal TouchButtons use Slide::Transfer plus analog with RightTrigger/LeftTrigger axes, if it has pedals. If it has none, add the Transfer and analog setup to its touch controls where it fits, without inventing a racing HUD.
  - The movement stick: axis lock only where the game wants it. Leave it as Both if steering in 2D is the design, and say why in the report.
  - Join prompt: if a natural place exists, show activeGamepad; nothing new is required.
- [ ] Delete any helper these replace (the examples-no-workarounds rule).
- [ ] Docs: a README "Touch and gamepad" update and the guide sections for every new API.
- [ ] Full build, full ctest, g++-15 and clang -Werror on the changed files, docs check.
- [ ] Commit `refactor(examples): batch 2 touch and gamepad API; docs`.
