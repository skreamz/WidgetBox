# Game input and navigation

WidgetBox is usable with a gamepad, a TV remote-style D-pad and a touch screen, as well as a keyboard and mouse. This guide covers the events a custom host feeds in, input families, stick navigation, focus neighbours and groups, bindings, tabs, the screen stack, button prompts, scaling presets, touch controls, the active pad and rumble, players, remapping and the performance budget. The runnable `widgetbox_game_menu` example (`examples/game_menu`) uses most of it.

Everything here is opt-in. With no preset, no focus group, no neighbour and no screen stack, layout and painting are unchanged. Input changed in a few ways a custom host can notice (section 1, "What changed for existing hosts"); the input family is tracked on every event.

## 1. The event API for custom hosts

`wb::sdl3::Platform` already feeds all of this. A host that owns its input (an engine, a console layer) queues the events itself, on the UI thread, through `Context::queueEvent(window, event)`.

- **Buttons.** `GamepadEvent{button, down, gamepadId, repeat}`. `GamepadButton` also has `LeftStick, RightStick, Guide, Misc, Touchpad, LeftTrigger, RightTrigger`.
- **Names are positions.** `A`, `B`, `X` and `Y` name the position on the pad (south, east, west, north), not the label printed on it. The built-in **activate is A (south) and back is B (east) in every family**, so on a Nintendo pad the button labelled B (south) activates. Button prompts show each family's own labels (section 8).
- **Axes.** `GamepadAxisEvent{axis, value, gamepadId}` with `GamepadAxis::{LeftX, LeftY, RightX, RightY, LeftTrigger, RightTrigger}`. Sticks run from -1 to 1 with +Y down (SDL's convention); triggers run from 0 to 1. The Context clamps the value and turns NaN into 0. An axis routes like a button: to the focused widget, bubbling, then to the modal. Only an axis nobody consumed reaches the stick-to-D-pad synthesis (section 3).
- **Triggers as buttons.** The Context synthesises `LeftTrigger` and `RightTrigger` button events from the trigger axes. A host with digital triggers queues those `GamepadEvent`s directly, and must not do both for one pad.
- **Devices.** `Context::queueGamepadDevice(GamepadDeviceEvent{id, connected, type, name})` goes through the same queue, so a pad's "added" is routed before its first button. `GamepadType` is `Generic, Xbox, PlayStation, Nintendo`. An "added" for a known id updates its type and name; a "removed" for an unknown id is ignored. `Context::gamepads()` lists the connected pads (`GamepadInfo{id, type, name}`) in connection order, and `gamepadConnected` and `gamepadDisconnected` are emitted while routing. A removed pad first releases its held directions and triggers.
- **The virtual pad.** Events with `kVirtualGamepadId` (-1) come from touch controls (section 10). They navigate, activate and trigger bindings like any pad, they never switch the input family and they are not in `gamepads()`.
- **Keys.** `KeyEvent::key` is what the key types under the user's layout, and `KeyEvent::position` is where it is: the key at that place on a US keyboard. The key above S has the position `W` everywhere, and on a French keyboard the key `Z`. Set both; a position you don't know stays `Key::Unknown`. Modifier keys (`isModifierKey`), the keypad's keys and Caps Lock are keys of their own. To show a key bound by its place, a `PlatformBackend` of yours overrides `keyAt(position)`, the `Key` printed there, and `keyLabel(position)`, its text when it has no `Key` (Ö).
- **The keyboard focus.** Call `Context::keyboardFocusLost()` and `keyboardFocusGained()` when a window loses or gets it, so that Alt+Tab binds no Alt in a remapping screen ([embedding guide](embedding-sdl3.md), section 2).

**What changed for existing hosts.**

- **Same-update draining.** Events queued while routing are routed in the same `update()`, in up to 8 passes. So are events queued after the gamepad poll, which includes those queued by posted jobs and timers that ran earlier in that update.
- **Unconsumed D-pad and A reach bindings.** When the built-in navigation or activation did nothing (no move at a list's edge, nothing focused to activate), the D-pad direction or A goes on to the button bindings (`Command::setGamepadButton`, `bindButton`).
- **A held D-pad direction is one hold.** A second `down` for a direction that is already held, without `repeat = true`, is treated as the same hold and ignored until its `up`. A host that signals its own repeats must send them with `repeat = true`; otherwise only the first press moves focus. A real press and a stick press of one direction also count as one hold (section 3).
- **Modifier and keypad keys are no longer `Key::Unknown`.** A handler that takes any key but `Unknown` as "press any key" now sees Shift too. `isModifierKey` tells the eight Shift, Ctrl, Alt and Super keys apart; Caps Lock and Num Lock are not among them.

SDL3 maps `SDL_GetGamepadType` to the family (Xbox 360 and One to Xbox; PS3, PS4 and PS5 to PlayStation; Switch Pro and the Joy-Cons to Nintendo; the rest to Generic) with `wb::sdl3::gamepadTypeFromSdl`. Paddles stay dropped.

## 2. Input families

`InputFamily` is `KeyboardMouse, Touch, Xbox, PlayStation, Nintendo, Gamepad` (`Gamepad` is a generic pad). `Context::inputFamily()` returns the current one (default `KeyboardMouse`), `setInputFamily` sets it and `inputFamilyChanged` is emitted on a real change, which also redraws every window. Setting the current family again is silent.

What switches the family, checked as each event is routed:

| Input | Switches to |
|---|---|
| a gamepad button down (not a repeat) | the pad's family from `gamepads()` (`Gamepad` if the id is unknown) |
| a stick or trigger axis with an absolute value of at least **0.5** | the pad's family |
| a touch or pen pointer Down | `Touch` |
| a mouse button Down, a wheel scroll, mouse moves adding up to **8 layout units** since the family last left `KeyboardMouse`, a key down (not a repeat) | `KeyboardMouse` |

Exceptions: `Key::Back` never switches; `Key::Unknown` (headset and media buttons, OEM keys SDL maps to nothing) never switches; a modifier key, Caps Lock or Num Lock alone never switches; text input and composition events never switch; while the family is `Touch` and a text-input widget is focused, key events do not switch (they come from the soft keyboard); `kVirtualGamepadId` never switches; disconnecting the active pad does not switch (the game decides what to show).

The starting family: `wb::App` starts mobile apps in `Touch`. `wb::sdl3::Platform` does not guess, and embedded hosts call `setInputFamily` themselves.

## 3. Dead zones, stick navigation and repeat

The left stick drives focus like a D-pad. `detail::GamepadState`, owned by the Context, is polled in `update()` after timers and before animations.

- Only `LeftX` and `LeftY` are synthesised; the right stick never is. The dominant axis wins, so one direction is held at a time.
- A direction **presses at 0.5 and releases below 0.35**, a hysteresis. Triggers use the same thresholds. A change of the dominant axis releases the old direction and presses the new one. Presses and releases become ordinary `GamepadEvent{DPad*}`s.
- **Repeat.** Only the four D-pad directions repeat, real or synthesised, after **0.4 s** and then every **0.1 s**, as `GamepadEvent{..., repeat = true}`. `Context::setNavRepeat(delay, interval)` changes it: a delay of zero, negative or not finite turns repeat off, and the interval is at least 1/240 s (a NaN or infinite interval counts as 1/240 s, as for `TouchButton::setRepeat`). One update yields at most one repeat per held direction, so a long frame never bursts. A real and a synthesised press of one direction on one pad count as one hold. Repeats go to the window the pad's last event went to; when that window is destroyed, every pad's held directions and triggers for it are dropped silently (no repeat or release reaches another window), and the pad's next event starts afresh.
- Built-in handlers that act on a press (A activates; B dismisses, rejects or cancels) ignore repeats. The D-pad consumers (`Slider`, `ScrollArea`, `Dropdown`, `Menu`, `GridView`) take them.
- Timing comes from `Context::time()`, so tests drive it with `update(dt)`. No timers are created for input.
- Events synthesised during `update()`, and events queued while routing (the virtual pad), are routed in the same update: the queue drains up to 8 passes.

## 4. Neighbours, groups, wrap and memory

Spatial navigation (D-pad, stick) picks the best candidate in the pressed direction. These controls shape it:

```cpp
play.setFocusNeighbor(wb::NavDirection::Down, &settings);  // an explicit target
quit.blockFocus(wb::NavDirection::Down);                    // stay put, consume the move
column.setFocusGroup(wb::FocusGroup{.vertical = wb::FocusWrap::Wrap});
```

- `FocusGroup{horizontal, vertical, remember}`. Each axis is `Escape` (default: the move leaves the group), `Stop` (consumed, focus stays) or `Wrap` (the move goes to the far side). `remember` (default true) makes the group remember its last focused descendant.
- `Widget::enterFocus()` focuses the widget if it is eligible, else a remembering group's eligible remembered descendant, else the first descendant Tab would stop at. It returns whether focus moved here or inside, and shows no focus ring by itself.
- **Order of a move.** The focused widget's neighbour for the direction (a block consumes; an eligible target, or one whose `enterFocus()` succeeds, wins; an ineligible target is ignored). Then the candidates of the innermost group (the whole window with none), with the usual cone and score; a winner inside a nested remembering group is redirected through that group's memory **only when it has an eligible remembered widget**: with none, the nearest widget in the pressed direction keeps the focus, as games do. With no winner, the group's own neighbour, then its wrap for that axis (`Escape` repeats the search one group out). With no group left the move is not consumed.
- A neighbour that is an ancestor container of the focused widget acts as a block: its `enterFocus()` finds focus already inside and focuses the same widget again, so the move is consumed and focus stays put.
- Eligible means drawn, enabled, focusable, in the same window and inside the modal region. Tab and Shift+Tab ignore groups and neighbours.
- **Lifetime.** Neighbours and the group memory are not owned. A neighbour is cleared when its target dies. The memory is an intrusive list that `~Widget` clears, not a watched `destroyed` connection (a connection per focus change would allocate), so it never dangles and a dead widget is never focused. A widget with none of these settings pays one pointer.

## 5. Bindings

Commands and bare bindings take gamepad buttons, like shortcuts:

```cpp
registry.add("save", "Save").setGamepadButton(wb::GamepadButton::Y);  // then connect its triggered signal
auto pauseBinding = registry.bindButton(wb::GamepadButton::Start, wb::ShortcutScope::of(window),
                                        [&] { pause(); return true; });  // keep the binding alive
```

A button down that the focused chain did not consume searches the scopes as keys do (widget scopes innermost out, window, application, fallback). For the D-pad and A the built-in navigation or activation runs first, then bindings when it did nothing; for every other button, bindings run first. Repeats reach only commands with `autoRepeat()` and handlers bound through `bindButton`; up events never trigger bindings. `commandsForButton(b)` lists the commands on a button.

## 6. Tabs

`TabView` switches pages with `LeftShoulder` and `RightShoulder` bubbled from inside it, including its bar, wrapping at the ends. It emits `currentChanged` as a user gesture and focuses the new page through `enterFocus()` (falling back to the bar). With nested TabViews the innermost wins. `setShoulderSwitching(false)` lets the shoulders bubble on. A focused bare `TabBar` takes shoulders as it takes Left and Right. In a right-to-left layout both go the way they point: `LeftShoulder` selects the next tab. Ctrl+Tab also goes through `enterFocus()`, so a page set up as a remembering group returns to its last widget.

## 7. The screen stack and its back rule

`ScreenStack` holds full-size screens, only the top one visible:

```cpp
auto& stack = root.add<wb::ScreenStack>();
stack.push<MainMenu>();            // created and owned; destroyed on pop
stack.push(existingPanel);         // an existing child; hidden, not destroyed, on pop
stack.pop();  stack.popTo(menu);   // pop returns false at depth 1
```

- Screens below the top keep their state but are hidden: not laid out, not painted, unless the top is translucent (`ScreenOptions::coversBelow = false`; see the [game UI guide](game-ui.md), section 1).
- A pushed screen without a group gets a remembering `FocusGroup`, so it returns focus to where it was. Push and pop focus the new top through `enterFocus()`.
- **Back.** With `setBackPops(true)` (default) and a depth above 1, the stack consumes a bubbled back input and pops. Back inputs are a gamepad B down (not a repeat), Escape (no modifiers, not a repeat) and `Key::Back`. At depth 1 it does not consume. Popups, dialogs and drags take back first.
- A top screen with nothing focusable makes the stack itself focusable (it skips Tab) so back still reaches it. Such a stack draws **no focus ring**: the built-in themes give `ScreenStack` a zero-width ring, and your theme can set one.
- When focus leaves the stack for nowhere (the top's focused widget is hidden, disabled or removed, or `Window::clearFocus()` runs), the next layout focuses the top again (`enterFocus()`), else the stack, so back keeps popping instead of reaching `Window::backRequested`.
- `setTransition(ScreenTransition{kind, seconds, ease})` with `Kind::Theme` (the screens' own appear and disappear triggers only), `Fade` or `Slide` (the incoming screen from the side `ScreenTransition::from` names, `SlideFrom::End` by default: the right, and the left in a right-to-left layout; mirrored on pop). A screen's own `ScreenOptions::enter` and `exit` override it for that screen. They animate transform and opacity only, so nothing relayouts. The exiting screen takes no input (a press held on it when the pop started is dropped, so it never clicks) and is hidden when its animation ends. A push or pop during a transition finishes the running one.
- Signals `pushed` and `popped` (`popped` fires before a created screen is destroyed). Screens are tracked through `childDetached`.

## 8. Button prompts

`ButtonPrompt` shows the icon of a button in the input family in use, live:

```cpp
bar.add<wb::ButtonPrompt>(wb::GamepadButton::B, "Back").setKey(wb::Shortcut{wb::Key::Escape});
bar.add<wb::ButtonPrompt>(command);        // follows the command's button, shortcut and label
```

In a gamepad family it shows the theme's icon for (family, button), else a built-in vector glyph; in `KeyboardMouse` the theme's icon for the key, else a keycap with the shortcut's text; in `Touch` the theme's icon, else nothing. With nothing to show the prompt and its label measure 0 x 0. `setFamily(f)` pins a family. The icon is 1.5 times the font size tall. Its role is `Image` and its label (else the shown control's name) is its accessible name.

Built-in glyphs (circles hold a letter or shape, pills hold text; D-pad glyphs are a cross with the pressed arm filled):

| button (position) | Xbox / Gamepad | PlayStation | Nintendo |
|---|---|---|---|
| A (south) | A | cross | B |
| B (east) | B | circle | A |
| X (west) | X | square | Y |
| Y (north) | Y | triangle | X |
| shoulders | LB RB | L1 R1 | L R |
| triggers | LT RT | L2 R2 | ZL ZR |
| sticks | LS RS | L3 R3 | LS RS |
| Start, Back | Menu, View | Options, Share | +, - |
| Guide, Misc, Touchpad | Guide, Share, Pad | PS, Mic, Pad | Home, Capture, Pad |

Remember that the names are positions: the Nintendo prompt for `GamepadButton::A` reads "B" because activate is the south button.

Skinning prompts: `Theme::setPromptIcon(family, button, NineSlice)` and `setPromptIcon(Key, NineSlice)`, or in a theme file:

```wbtheme
@prompts xbox { a: image("xbox-a.png", 2x); left-trigger: texture("ui/lt"); }
@prompts keyboard { escape: image("esc.png"); "1": image("one.png"); }
```

Families: `keyboard`, `touch`, `xbox`, `playstation`, `nintendo`, `gamepad`. Controls: `a b x y dpad-up dpad-down dpad-left dpad-right start back left-shoulder right-shoulder left-stick right-stick guide misc touchpad left-trigger right-trigger`; in `keyboard` the names are `Shortcut` key names, case-insensitive. Key names that lex as numbers or punctuation (`"1"`, `"-"`, `"="`) must be quoted. The value is anything a `mark` accepts (`image()`, `image-set()`, SVG, `texture()`, `frames()`); `none` is ignored (it cannot remove a built-in glyph). An unknown family or control is an Error like any other theme-file error (`unknown prompt family 'x'`, `unknown prompt control 'x'`, at its line): the theme does not load, but parsing continues so later diagnostics are reported too. Icons are marks: tinted by `mark-tint`, and hot reload replaces the table.

## 9. Presets and overscan

`Context::setScalePreset(ScalePreset)` rescales the UI for the display. `ScalePreset{name, scale, fontScale, minTargetSize, overscan, safeMargin}`:

| preset | scale | fontScale | minTargetSize | overscan | safeMargin |
|---|---|---|---|---|---|
| `wb::presets::desktop()` (default, the identity) | 1 | 1 | 0 | 0 | 0 |
| `tv()` | 1.5 | 1.25 | 48 | 0.05 | 0 |
| `handheld()` | 1.25 | 1.1 | 40 | 0 | 8 |
| `phone()` | 1 | 1 | 48 | 0 | 8 |

Values are sanitised (scale to [0.25, 8], fontScale [0.5, 4], minTargetSize [0, 256], overscan [0, 0.2]; non-finite values reset; negative margins become 0). `userScale()` is the host's `setUserScale` times the preset's `scale`. A change relayouts once and re-resolves styles without animating; `scalePresetChanged` is emitted.

**Design resolution.** A UI laid out for one size (a game's 1920 x 1080) is fitted with `wb::fitScale(available, design, wb::ScaleFit::Contain)`: `Contain` shows the whole design, `Cover` fills the space and overflows one axis, `Width` and `Height` fit one axis. `wb::App` does it for its main window when `AppOptions::designSize` is set (`designFit` picks the fit): it keeps `setUserScale` up to date on every resize, and a preset's `scale` still multiplies in. A multi-window app calls `fitScale` from each window's `resized` itself. To react to a size in layout units, connect to `root().resized`.

With `minTargetSize > 0` every focusable widget measures at least that size on both axes, and `ItemView` rows and `TabBar` tabs at least that tall. A widget with both preferred sizes set (`layout().preferred` width and height) is not measured, so it keeps the explicit size and the floor does not apply to it.

**Overscan and the safe rect.** Each edge of `Window::contentRect()` is inset by `max(platform safe inset, overscan x window dimension) + safeMargin`. `setRespectSafeArea(false)` turns it all off. `Window::safeRect()` returns the same rect even then, for HUD anchors; `safeInsets()` stays the raw platform value.

## 10. Touch controls

`<widgetbox/touch_controls.hpp>`:

- `VirtualStick`: a Floating (default; the base appears under the finger) or Fixed stick. `setRadius` (default 64, [8, 512]), `setDeadZone` (default 0.15, [0, 0.9]). `value()` is the finger's offset over the radius in the unit disc, 0 below the dead zone and rescaled above it. `moved` fires once per update in which the value changed; Up, Cancel, hiding, removal, losing the capture or a switch away from Touch emits `moved(0)` then `released`, once. A second pointer is ignored. `setGamepadStick(Left | Right)` also queues `GamepadAxisEvent`s with `kVirtualGamepadId`, so a left virtual stick moves focus. `setAcceptsMouse(true)` is for desktop testing. Parts: `base` and `knob`.
- `TouchButton`: a touch Down presses and the button stays down while the finger slides off. Several work at once, each with its own pointer. `setHold` (default 0.5 s; 0 disables) fires `held`; `setRepeat(delay, interval)` fires `repeated`. `setGamepadButton` queues virtual `GamepadEvent`s. It has the Pressed state while down and is not focusable.
  - **Slide modes.** `setSlide(TouchButton::Slide::Keep)` is the default. `Release` lets go at the finger's first move outside the button, and the rest of that touch is ignored. `Transfer` hands the press to another `Transfer` button in the same `TouchControls` when the finger slides onto it (released here, pressed there), so a thumb rocks between GAS and BRAKE, or FIRE and JUMP, without lifting.
  - **Analog.** `setAnalog(TouchButton::Analog{.axis = wb::Orientation::Vertical, .invert = true})` makes `value()` the finger's position along the button, 0 to 1, with a dead zone (default 0.05); `valueChanged` fires once per update. `setGamepadAxis(wb::GamepadAxis::RightTrigger)` also queues it as a virtual trigger, so a pedal drives a game that reads the pad's triggers. Without `setAnalog`, `value()` is 1 while down.
- `VirtualStick::setAxes(wb::StickAxes::Horizontal)` (or `Vertical`) locks the stick to one axis: the other reads 0 and the dead zone applies to the free axis alone. Use it for steering or a side-scroller; the default `Both` is for walking in 2D.
- **Hit slop.** `widget.setHitSlop(wb::Insets::all(12))` lets a pointer find a small widget a little outside its bounds. A neighbour's real bounds still win over the slop, and among overlapping slops the nearest widget wins. Any widget can have it; small touch buttons are the usual case. `Window::widgetAt(point, type)` runs the same hit test routing uses, slop included, for a host that must decide where a press goes before routing it (a game's in-world screen behind the HUD).
- `TouchControls`: a `Canvas` placing its children by anchors inside `Window::safeRect()`. Empty space passes the pointer through. It shows only in the `Touch` family unless `setAlwaysVisible(true)`, and a switch away first releases every held control.

Hold and repeat are polled from `Context::time()` through a Context-owned list. Window or Context teardown drops held controls silently (no `released`, no virtual events); removing a control inside a live window releases it.

## 11. The active pad and rumble

`Context::activeGamepad()` is the pad used last (a button down, or a stick or trigger past 0.5), any pad but the virtual one; `activeGamepadChanged` tells of a change. It is nullopt before any pad input and after the active pad disconnects. `Context::rumble(id, low, high, seconds)` rumbles a pad's low- and high-frequency motors (strengths 0 to 1, up to 10 s; 0 stops it) and returns false without a platform, for the virtual pad or an unknown id, so a game can call it without checking:

```cpp
if (auto pad = ctx.activeGamepad()) ctx.rumble(*pad, 0.2f, 0.5f, 0.1);  // a shot's kick
```

## 12. Players and per-player focus

Couch co-op gives each player a pad: `Context::setGamepadPlayer(padId, player)` (players are 0, 1, ...; a negative player clears it), shown in `GamepadInfo::player` and passed to the platform (SDL sets the pad's player index, which lights its player LED where it has one). `gamepadForPlayer(player)` finds the pad. Nothing is automatic: a "press A to join" screen assigns players from `activeGamepadChanged`.

`widget.setPlayerScope(player)` makes a subtree that player's focus area. The player's pad then navigates and activates inside it with a focus of its own (`Window::playerFocus(player)`, `setPlayerFocus`), while the window's focus (keyboard, mouse, touch, screen readers) stays where it is. The player-focused widget has the Focused state and `Widget::hasAnyFocus()`, but not `hasFocus()`. Its other buttons reach bindings scoped to the player's focused widget and its ancestors. Pads with no player, or whose player has no scope, route as before.

## 13. Remapping

`Context::captureNextInput(options, done)` takes the next pad button, trigger (`options.triggers`, default on), stick direction (`options.sticks`), key (`options.keys`), mouse button (`options.mouse`) or turn of the wheel (`options.wheel`) before any routing, from any real pad, and calls `done` with a `CapturedInput`. The pad's Back, or Escape while keys are off or with `options.escapeCancels`, cancels (`CapturedInput::cancelled()`), as does `options.timeoutSeconds` or `cancelInputCapture()`. The taken input and its release never reach the UI, so a taken mouse press clicks nothing under the pointer. The form with an owner widget drops the capture silently when the owner goes. It also cancels it (`done` gets a `CapturedInput` that is `cancelled()`) as soon as the user can't reach the owner any more: it or a parent is hidden or disabled, another tab or a pushed screen covers it, it is in no window, or a modal dialog that it is not in opens in its window. The input that comes next then goes to what is there, so the dialog's buttons work at once. An owner inside the dialog captures as usual. An owner that is scrolled out of view, see-through or without the focus, or in a minimised window, goes on, as does one moved to another window where it can be reached. The form without an owner doesn't look at any widget.

For keys and the mouse, `CapturedInput::input` holds a `Key`, a `MouseButton` or a `WheelDirection`; `mods` has the modifiers held (`options.combinations`, default on) and `position` the key's place. The click that started the capture is not taken, nor is the second press of a double click on that button. A key whose character has no `Key` (ö or ß on a German keyboard) is taken as `Key::Unknown`, and `position` says which key it is. Modifiers route as usual until `options.modifierKeys` is on. Then Ctrl followed by S gives S with `mods.ctrl`, and Ctrl pressed and released alone gives `Key::LeftCtrl`; with `combinations` off a modifier is taken as soon as it is pressed, which suits a game that binds Shift to sprint (Alt+Tab then binds Alt). A modifier that goes up because the window lost the focus is not taken, nor is one still held when the focus comes back. Caps Lock and Num Lock are taken on their press, and are never in `mods`.

`BindingButton` (`<widgetbox/binding_button.hpp>`) is the remapping screen's button. It shows its binding as a `ButtonPrompt` (in the active pad's family even under the mouse), captures when activated and emits `captured`. It does not apply the result: the app does, and settles conflicts its own way.

```cpp
auto& b = row.add<wb::BindingButton>(fire.gamepadButton());
b.captured.connect([&](const wb::CapturedInput& r) {
    if (auto button = r.button()) fire.setGamepadButton(*button);  // a button, or a trigger
});
fire.changed.connect([&] { b.setBinding(fire.gamepadButton()); });
```

Both rebinding buttons say what they show. Without a binding that is "Not set"; during a capture it is the capturing text. A button that you don't name has its binding as its accessible name. One that you name (`setLabel("Fire")`, `setAccessibleName`, `setLabeledBy`) has it as its description, and your own `setAccessibleDescription` or an invalid reason follows it: "W. Hold to run". So give the button a name and leave the binding to it. Without one, a new binding is also a new accessible name, and a screen reader may say it twice. The button announces the capturing text once when a capture starts, and the binding once when it ends, after your `captured` handler has called `setBinding`. To say more, as "Fire: W. Move forward has no key now.", call `announce` in the handler; the button then says nothing of its own. Nor does a button that the handler removes, so if you build the rows again there, announce the result yourself. A button that can't be reached any more, as described above, ends its capture with a cancel in `captured`, and is silent about it. `setText` puts a text of yours beside the prompt, and in place of "Not set". It is spoken too, before the binding, makes room for the capturing text and comes back at the end.

`CapturedInput::button()` gives a captured button, or a captured trigger as the `GamepadButton` of the same name (what `Command::setGamepadButton` takes); a stick direction, a key, the mouse or a cancel give nullopt. `setCaptureOptions` sets what the button's capture takes. To let Back be bound, turn `backCancels` off, give a `timeoutSeconds` as the pad's way out, and say so with `setCapturingText("Press a button (wait to cancel)")`. Show the keys beside the pad bindings with a key prompt, `ButtonPrompt(wb::Shortcut{wb::Key::E})`, which shows the key in every family. To save bindings, `wb::gamepadButtonName(b)` gives a stable name (`"LeftShoulder"`), and `wb::parseGamepadButton(name)` reads it back (ignoring case and hyphens, so the theme file's `left-shoulder` works too).

`KeyBindingButton` (`<widgetbox/input_binding.hpp>`) is its partner for the keyboard and the mouse. It shows an `InputBinding` (a key, a mouse button or a way of the wheel, with the modifiers to hold) and by default takes all of these, modifier keys alone included; Escape or the pad's Back cancels, and the pad's other buttons do nothing meanwhile. `captured` gives the new binding, or nullopt for a cancel:

```cpp
auto& b = row.add<wb::KeyBindingButton>(forward);  // an InputBinding of the game's
b.setPhysical(true);                               // bind by place: WASD is ZQSD on a French keyboard
b.captured.connect([&](const std::optional<wb::InputBinding>& r) {
    if (r) b.setBinding(forward = *r);
});
```

The game asks the binding about each event: `forward.matches(e)` is true for its press and its release. Other modifiers don't matter, so W walks while Shift sprints, and a release matches whatever is held, so nothing stays pressed when Shift is let go first. A wheel binding matches every `ScrollEvent` that way, which a smooth wheel sends several of for a notch; `ScrollEvent::mods` has the modifiers held. Save a binding with `save()` (`"Ctrl+S"`, `"Mouse Secondary"`, `"@W"` for a place), which is the same in every language, and read it with `InputBinding::parse`. `text()` is what to show (`"Left Shift"`, where `save()` gives `"LeftShift"`), and `ButtonPrompt(binding)` shows it. A letter without a `Key` is always bound by its place. A host that leaves `KeyEvent::position` Unknown has the key stand for the place, in `matches` and in a capture, so the WASD of a by-place game works there as on a US keyboard. After a change of the keyboard's layout, set a place's binding again to show what is printed there now.

## 14. Lifetime notes

- Neighbours and group memory: see section 4 (an intrusive list cleared by `~Widget`).
- A virtual stick or button holding a pointer is released when the widget is hidden or removed.
- Nothing here focuses a widget that is hidden, disabled, pending removal, in another window or outside the modal region.

## 15. Performance budget

These allocate nothing in a steady frame (the allocation tests count them): the gamepad poll, repeats and stick synthesis; focus moves driven by a held D-pad or stick; a held touch button's hold and repeat; a dragged stick; prompt painting; family checks. Growth may allocate: a new device, the first press of a button, a family switch that relayouts prompts, a push or a pop.

## 16. Not supported

Right-stick scrolling, per-preset rules in theme files, binding sticks through `BindingButton` (`captureNextInput` with `sticks` captures one for your own control), a mouse button or the wheel as a command's shortcut (test an `InputBinding` with `matches`, section 13), key sequences such as Ctrl+K, Ctrl+S.
