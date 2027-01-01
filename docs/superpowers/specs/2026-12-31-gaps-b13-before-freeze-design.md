# Gap batch 13, what is hard to change after 1.0: design

Date: 2026-12-31. Status: approved 2026-12-31. First of five batches from the final gap audit
(`docs/superpowers/notes/2026-12-31-v1-final-gap-audit.md`), gaps 53a to 53f.

## Intent

These six gaps change a type, a default or what existing apps see. After 1.0 each would break someone,
so they go first.

## Approaches

- **Change the types now (chosen).** One clean API at 1.0. Two of the changes break source today.
- **Add a second API beside each old one.** Nothing breaks, but 1.0 would start with a TimeField that
  has two kinds of value and two kinds of input capture.
- **Leave them for 2.0.** Most PC games couldn't use the controls screen until then.

## Decisions

### 1. Changing controls (53a)

- **`Key` gets the missing keys:** left and right Shift, Ctrl, Alt and Super, Caps Lock, the keypad's
  digits and signs, the extra key beside left Shift on European keyboards, Print Screen, Pause, Scroll
  Lock and F13 to F24. Keypad Enter stays `Key::Enter`.
- **Modifier keys arrive as themselves**, not as `Key::Unknown`. `isModifierKey(Key)` tells them apart.
  Alone they still do nothing in any widget.
- **`KeyEvent::position`:** the key at the same place on a US keyboard. WASD then works on a French
  keyboard. `PlatformBackend::keyAt(position)` gives the key printed there, for the prompt.
- **`CapturedInput` can hold a `MouseButton` or a `WheelDirection`**, and tells the modifiers held and
  the key's position. New options, all off: `mouse`, `wheel`, `modifierKeys` (a modifier alone counts)
  and `escapeCancels` (when keys are taken). The press, its release and its click reach no widget.
- **New `KeyBinding`:** a key with modifiers, a key by position, a mouse button or a wheel direction.
  It has `matches(event)`, text to show, and text to save and read back.
- **New `KeyBindingButton`**, the keyboard and mouse partner of `BindingButton`. It shows a
  `KeyBinding`, captures a new one, and leaves accepting it to the app. Escape cancels.
- Commands still take shortcuts, not mouse buttons. A game tests its own with `matches`.

### 2. HDR through SDL_GPU (53b)

- Float targets get linear light, as the Vulkan renderer writes it. `RenderTarget::sdrWhiteScale`
  (default 1) sets the brightness of white. UNORM and `_SRGB` targets stay as they are.
- Layers, backdrops and `sceneTexture` follow the same rule. The tests compare both renderers' pixels.
- HDR10 (PQ) swapchains stay unsupported in both, and the guide says so.

### 3. Headings and links (53c)

- `AccessRole::Heading` and `AccessRole::Link`, on all five platforms.
- `Widget::setAccessibleHeading(level)`, 1 to 9; 0 clears it. Android and iOS have no levels and get a
  plain heading. Android has no link role either, so there the word "link" is spoken.
- A Dialog's title becomes a heading.

### 4. TimeField (53d)

- The value becomes `std::optional<TimeOfDay>` in `time()`, `setTime` and `timeChanged`, as DateField's
  is. `TimeField()` starts empty and shows "--:--".
- Delete or Backspace empties it. `setClearable(false)` prevents that, for an alarm that needs a time.
- Typing or stepping in an empty field starts from 00:00, or from the earliest time allowed. There is
  no half-filled state.
- `setRange(earliest, latest)`; 22:00 to 06:00 goes over midnight. A time outside shows with an
  invalid reason and `time()` keeps the last good one, as in DateField.
- The first of two digits commits at once. When the second makes the time a refused one, `time()` goes back to what it was
  before the first, and `timeChanged` reports that.
- While typing, the reason shows only when no value of the segments still to come, AM/PM included, could bring the time
  into the range. Left, Enter, a step and leaving the field give it at once.
- A screen reader hears the current segment and then the reason.

### 5. Text fields (53e)

- `copy`, `cut`, `paste`, `undo` and `redo` become public, with `canUndo` and `canRedo`.
- A right-click opens the menu TextEdit has: Undo, Redo, Cut, Copy, Paste, Select All. **It is on by
  default**, also in ComboBox, NumberField and the library's own fields. `setEditMenu(false)` turns it
  off, and `contextMenuOpening` lets the app add items. A password can't be cut or copied.
- **An app's Edit menu:** `Window::performEdit(EditAction)` and `canPerformEdit` act on the text widget
  that has the focus, or had it before the menu opened.

### 6. Tooltips on disabled widgets (53f)

- A mouse resting on a disabled widget shows its tooltip, or its parent's. **On by default:** it is where
  users look for the reason. The widget still gets no highlight, no hover signal and no clicks.
- With it, the bug that a tooltip opens over the targets while a gamepad carries an item is fixed.

### 6b. Two reported faults (53g, 53h), added 2027-01-01

- **Wrapped text.** A glyph's line comes from the shaped text, never from its height, so the dots below an
  Arabic letter stay with it.
- **Scrolling from a disabled widget.** A touch drag that starts on a disabled widget scrolls the area around
  it. A tap there stays dead, for the widget and for everything around it.

### 7. Lists that may grow

The docs will say that `Key`, `AccessRole`, `AccessAction`, `Cursor` and the captured input's kinds can
get new values in any 1.x release, so a `switch` over them needs a `default`. Later additions then don't
count as breaking.

## The examples

- game_ui's controls screen gets a column of `KeyBindingButton`s, and its "Left click" label goes.
- inventory loses its own check that hides cards during a drag.
- editor_shell's Edit menu gains Cut, Copy and Paste through `performEdit`. The dashboard's page title
  and card titles become headings.

## Not in this batch

Mouse buttons as command shortcuts; chords such as "Ctrl+K, Ctrl+S"; HDR in `wb::App` on SDL.

## Compatibility

For the release notes. Code that no longer compiles: uses of `TimeField::time()` and `timeChanged`, and
a `std::visit` over a captured input. Changed behaviour: modifier and keypad keys are no longer
`Key::Unknown`; float SDL_GPU targets get linear light; text fields open a menu on a right-click;
disabled widgets show tooltips; a default TimeField is empty.

## Testing

Unit tests for every rule above, and pixel tests on AMD, NVIDIA and software graphics for section 2.
Each platform's role table is tested as today. Speaking with a real screen reader and an HDR screen go
on the hardware checklist.
