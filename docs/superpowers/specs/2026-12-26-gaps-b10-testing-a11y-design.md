# Gap batch 10, testing and accessibility: design

Date: 2026-12-26. Status: approved by the user 2026-12-26. Part of the v1.0 gap programme
(docs/superpowers/notes/2026-12-20-v1-gap-audit.md): gap 30 (a public UI test driver), gap 14 (a
"labelled by" link), and the accessibility Edit action the user added on 2026-12-26.

## Intent

An app author should be able to test their UI the way a user works it: click Save, drag a row, type
a name, press a pad button, and see what happened, without a window on screen. Today everyone writes
those helpers again: dozens of our own test files and most of our larger examples do, with the same
traps (positions scaled by the UI zoom, clicks on widgets scrolled out of view, the Cmd or Ctrl key).

A control whose name is a Label beside it should be able to say so once, instead of a copied text
that goes stale when the label changes. And a TalkBack user on a touch screen should be able to open
the in-place editor that batch 9b added.

## Approaches

For the test driver:
- **A small class over the public event queue (chosen).** It queues the events a platform would and
  runs updates. It works with any test framework, needs no window or GPU, and takes the same path as
  real input.
- **Calling widgets directly** (`button.activate()`). Simple, but it skips hit testing, focus,
  capture and gestures, where most UI bugs are.
- **Driving through the accessibility actions.** Good for names, but it has no drag, wheel, touch or
  pad. The driver borrows only its names, to find things.

For the label link: a pointer from the control to its label (chosen), or from the label to its
control as HTML's `for`. The control is what is described, one label may name several controls, and
platforms store the link on the control.

## Goals and decisions

### 1. TestDriver (gap 30)

New header `widgetbox/test_driver.hpp`, in the core library. `widgetbox.hpp` does not include it, so
an app that does not use it pays nothing.

- `TestDriver(Window&)` drives one window. Popups, menus and dialogs shown in it are reached too.
- **Targets.** Every pointer call takes a `Widget&`, a point in the window's layout units, or a
  target found by name; a rectangle, such as a row's, means its centre. The driver applies the UI zoom and render transforms.
- **Finding.** `find(name)` and `find(name, AccessRole)` look for what a screen reader would call it,
  including rows, cells and tabs that are not widgets. `findByTag(tag)` finds a widget by its tag.
  None or several matches is a failure that lists what was there. `exists(name, role)` only asks.
  When several things share a name, those with the roles Text, Generic, Group, Image, Tooltip, Row,
  TabPanel, Menu, Dialog, Window and ScrollArea step back if that leaves exactly one: a slider wins
  over the label that names it, a button over the dialog of its name. Giving a role finds the others.
- **Pointer:** `click` (with modifiers, a button and a click count), `doubleClick`, `rightClick`,
  `hover`, `drag(from, to)`, `wheel`, and `press`, `moveTo` and `release` for a drag held half way.
- **Touch:** `tap`, `longPress`, `swipe`, `pinch`. They use the context's own gesture timings.
- **Keyboard:** `key(Key, Modifiers)`, `shortcut("Primary+S")` in the syntax of `Shortcut`, with Cmd
  or Ctrl chosen for the context, and `type(text)`.
- **Gamepad:** `pad(button)`, `padAxis(axis, value)` and `connectPad(type)`.
- **Time:** `wait(seconds)` runs frames of 1/60 s; `waitUntil(condition, timeout, what)` runs them until
  it holds, and `what` says in its error what was awaited. Time is the context's own, so nothing
  sleeps. `setFrame(fn)` replaces the plain `Context::update(dt)`, for a game that runs its own step
  first.
- **Acting on a widget is what a user could do.** It is scrolled into view first. If it is hidden or
  disabled, has no size, or something else covers it, the call fails and says what is in the way.
  `hover` and `wheel` accept a disabled widget, as a user's mouse does.
  A point is used as it is.
- **Failures throw `TestDriverError`** with a sentence for the author. Every test framework reports an
  exception, and the test stops at the wrong step instead of a later one.
- `send(event)` queues any other event, such as a file dropped from outside or a key held down.
- `tree()` returns the accessibility tree as text, to print when a test fails.

### 2. The label link (gap 14)

- `Widget::setLabeledBy(Widget* label)`, and `labeledBy()`. Null clears it, and destroying the label
  clears it. The spelling follows the API's `Color` and `Center`.
- The control's accessible name is then the label's, read each time it is described, so it follows a
  changed or translated text. An app's own `setAccessibleName` still wins; the link wins over the
  widget's own text.
- One step only: a label's own link is not followed, so two widgets that name each other are safe.
- `AccessInfo::labeledBy`, the label's node, goes to the platforms that have a relation: AT-SPI
  LABELLED_BY, UIA LabeledBy, macOS title element, Android `setLabeledBy`. iOS has none and gets the
  name. A label hidden from screen readers still names its control, without a relation.
- `DragLabel::setTarget` sets the link itself, unless the app has set one.
- Clicking a label does not focus its control: this is for names only.

### 3. The Edit action

- `AccessAction::Edit`, appended. A row or cell offers it exactly where it offers SetText: the view is
  editable and the model's `canEdit` allows it. It runs `beginEdit`, so focus moves into the editor and
  the reader follows.
- Named "Edit" as a custom action on Android, iOS and macOS, and "edit" on AT-SPI. UIA has no pattern
  for it and edits through its Value pattern, as today.
- It has batch 9b's protection: refused when the row or cell is no longer the one the reader was told
  of. Activate keeps its meaning. The word is English until batch 11.
- TextField, ComboBox and NumberField do not offer it: activating them already edits.

### 4. Examples

- Every example that drives itself, and the example tests, use TestDriver, and their own click, drag,
  key and type helpers go. game_ui's tour runs inside the app's real event loop, one
  step a frame, so it keeps its step list.
- theme_switcher and game_ui's settings use `setLabeledBy` or `DragLabel` instead of copied names,
  wherever a visible label is there.
- The library's own unit tests keep their helpers: many queue odd events on purpose.
- A new guide, "Testing your UI", with a complete test. The accessibility guide gets the label link
  and the Edit action.

## Non-goals

- Screenshots and image comparison; recording and replaying a user's input.
- Driving an app from another process, or a running `App` loop.
- A public layout counter (decided against in the audit).
- Driving several windows with one driver: use one for each.

## Compatibility

Additive, apart from these, which go in the release notes:
- a `switch` over every `AccessAction` needs a case for Edit. This is why it comes before 1.0;
- `AccessInfo` gains a last field, so code that lists every field in order is unaffected;
- a NumberField with a DragLabel and no accessible name is now read with the label's text;
- a subclass with its own `setLabeledBy` or `labeledBy` hides the new ones.

## Testing

Written first, including:
- each driver call against real widgets, at several UI zooms, under a render transform, inside a
  scrolled area and a popup, with Apple and other modifiers;
- each failure and its message: covered, hidden, disabled, missing, several matches, a timeout, and a
  widget destroyed by the click that hit it;
- the label link through text changes, destruction of either side, hiding, reparenting and two widgets
  naming each other; the relation in each bridge's mapping, and on the private bus for AT-SPI;
- Edit in list, tree, grid and table, refused after the row changed, and in each bridge's mapping;
- describing an unchanged tree with labels still allocates nothing.

Before asking to merge, the usual full checks plus the Apple-like local build that caught batch 9b's
macOS compile error. By hand on hardware: the relation and the Edit action with TalkBack and VoiceOver.

## Risk

Low. The driver only uses the public queue. The bridges carry the most risk: the Apple ones are
compiled only in CI.

## Left to the builder

Exact overloads and the target type's name, the wording of messages, step counts for drags, and how
names are looked up when no screen reader is running.
