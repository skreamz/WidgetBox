# Gap batch 2: touch and gamepad — design

Gaps 15 and 25 of `docs/superpowers/notes/2026-12-20-v1-gap-audit.md`. Additive API; existing
behaviour stays the default everywhere.

## Why

A racing-game user found that on-screen pedals can't be played the way phone racers are: a
finger sliding from GAS to BRAKE does nothing, a pedal is on/off only, the steering stick also
steers up and down, and small buttons are hard to hit. On the pad side, games can't let players
rebind buttons, rumble a pad, tell which pad is in use, or run a couch co-op menu.

## Goals and non-goals

- Goals: everything in gaps 15 and 25, usable from the examples without helpers (game_ui's
  read-only bindings screen becomes a real remapping screen).
- Non-goals: motion sensors, touchpads on pads, haptics on phones, adaptive triggers, pad LEDs
  beyond what player numbering sets.
- Anti-goal: anything that changes how today's TouchButton, VirtualStick or pad routing behave
  for an app that doesn't opt in.

## Approaches considered

1. **Options on the existing controls plus small Context additions** (chosen). Slide, analog and
   axis lock are settings on TouchButton and VirtualStick; rumble, active pad and players are on
   Context; capture is a Context call plus one ready-made widget. Fits the current classes and
   keeps one input path (the virtual pad).
2. A new `Pedal` widget and a `PlayerManager` object. Cleaner names, but duplicates TouchButton's
   press/hold/virtual-pad machinery and splits the pad state in two.
3. Leave it to apps (raw pointer events and SDL calls). That is the workaround the gap list
   exists to remove.

## Design

### Touch (gap 15)

1. **Sliding between buttons.** `TouchButton::setSlide(Slide)`, `enum class Slide { Keep, Release,
   Transfer }`:
   - `Keep` (default): today's behaviour; the button holds its finger until release.
   - `Release`: sliding off releases it (released fires; no click-like semantics).
   - `Transfer`: sliding onto another TouchButton in the same `TouchControls` whose slide is also
     `Transfer` and which is not down releases this one and presses that one, handing over the
     pointer capture. Sliding onto empty space keeps the button down, so a wobbling thumb doesn't
     drop the pedal, and a later slide onto a Transfer button still moves the press there.
   - The press and release signals, holds, repeats and virtual-pad events fire exactly as for a
     fresh press and a normal release.
2. **Analog output.** `TouchButton::setAnalog(std::optional<Analog>)`, `struct Analog { Axis axis
   = Axis::Vertical; bool invert = false; float deadZone = 0.05f; }` (Axis from layout):
   - While down, `value()` is the finger's position along the axis inside the bounds, 0 at the
     start edge (top or left) and 1 at the end edge, clamped, inverted on request; outside
     analog mode `value()` is 1 while down and 0 otherwise.
   - `Signal<float> valueChanged`, once per update in which it changed (the touch poll, like
     VirtualStick::moved).
   - `setGamepadAxis(std::optional<GamepadAxis>)` queues `GamepadAxisEvent{axis, value}` on the
     virtual pad for every change and 0 on release (typical: RightTrigger for gas, LeftTrigger for
     brake). It works with or without a gamepad button set.
   - Pointer pressure is not used: PointerEvent has none today, and position is what phone
     racers use.
3. **Stick axis lock.** `VirtualStick::setAxes(StickAxes)`, `enum class StickAxes { Both,
   Horizontal, Vertical }`: the locked axis reads 0 and the dead zone applies to the free axis
   alone. Default Both.
4. **Hit slop, for every widget.** `Widget::setHitSlop(Insets)` extends where a pointer press
   finds the widget beyond its bounds:
   - The real bounds always win: a point inside any widget's own bounds hits as today.
   - Slop is consulted only when the normal hit test lands on an ancestor of slop owners (empty
     container space). Among the slop owners whose grown rect contains the point, the one whose
     bounds are nearest wins; ties go to the topmost.
   - Negative and NaN insets count as 0. Hover follows the same rule. Accessibility bounds don't
     change.

### Gamepad (gap 25)

5. **Active pad.** `Context::activeGamepad()` returns `std::optional<int>`: the pad whose button
   down or stick/trigger push (the input-family rule's thresholds) came last; `Signal<int>
   activeGamepadChanged`. The virtual pad never becomes active; a disconnected active pad clears
   it.
6. **Rumble.** `bool Context::rumble(int gamepadId, float low, float high, double seconds)`;
   strengths clamp to [0, 1], seconds to [0, 10]; 0 strength stops. New virtual on
   PlatformBackend, `rumbleGamepad(int id, float low, float high, std::uint32_t ms)`, default
   returns false. SDL3 maps it to `SDL_RumbleGamepad`. Returns false for the virtual pad, an
   unknown id, or a pad without rumble.
7. **Players.** `GamepadInfo` gains `int player = -1`. `Context::setGamepadPlayer(int id, int
   player)` (SDL3 also sets the pad's player LED), `std::optional<int> gamepadForPlayer(int)`.
   Not automatic: a game assigns players (a "press A to join" screen does it from
   activeGamepadChanged).
   - **Per-player focus:** `Widget::setPlayerScope(std::optional<int> player)` makes the subtree
     a focus area for that player's pad: it keeps its own focused widget (shown with the Focused
     state), that player's D-pad, stick navigation, A and B act inside it, and the other pads'
     events skip it. Keyboard, mouse, touch and screen readers keep using the window's one focus,
     which can also enter a scope as today. Pads without a player, and pads whose player has no
     scope on screen, route as today. This is for co-op menus such as character select.
8. **Remapping.**
   - `Context::captureNextInput(InputCaptureOptions, std::function<void(CapturedInput)>)` takes
     the next pad button (optionally a stick or trigger past 0.5, optionally a key) before any
     routing, then calls back once. `CapturedInput` is a variant of GamepadButton, a stick
     direction, a trigger, and Key. Back on a pad and Escape cancel unless the options allow them;
     it times out after `timeoutSeconds` (default 0, never). `cancelInputCapture()`. One capture
     at a time; a second replaces the first, whose callback gets a cancelled result.
   - A ready-made `BindingButton` widget: it shows the current binding with the ButtonPrompt
     glyph for the active family. Activating it starts a capture and emits `Signal<CapturedInput>
     captured`; the app applies it, e.g. with `Command::setGamepadButton`.
   - Names for saving: `std::string_view toString(GamepadButton)` and `std::optional<GamepadButton>
     parseGamepadButton(std::string_view)`, using the shortcut grammar's names.

### Examples (rule: each batch moves the examples onto its API)

- game_ui: settings becomes a real remapping screen (BindingButton), the HUD's touch pedals use
  Transfer plus analog triggers, and the steering stick locks to Horizontal.
- If game_ui has a two-player-ready spot (e.g. a join prompt), it shows activeGamepad; a full
  co-op screen is not required.

## Left to the builder

- How the transfer finds its target. The rule is fixed: same TouchControls, Transfer slide, not
  down, topmost under the finger.
- Where per-player focus lives inside Window, and its tests against the existing focus rules.
- Tests for each item, including a release in every path (remove, hide, family switch) for the
  new touch modes, and the cases in the touch_controls.hpp header comment.
