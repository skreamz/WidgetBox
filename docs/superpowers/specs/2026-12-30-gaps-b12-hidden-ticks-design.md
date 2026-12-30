# Hidden widgets that animate let the app rest

Status: approved 2026-12-30. An addition to batch 12, on the same branch.

## Problem

A widget's own animation step (`startTicking`, `tick`) asks for a new frame every time it runs, seen or
not, and keeps the loop awake until it stops. So these keep an app drawing while they are hidden:

- `ValueBar`, `Counter`, `Crosshair` and `Switch`, until their animation ends. If the value keeps
  changing, that can be all the time.
- `ScrollArea`, for as long as a refresh runs, because its spinner has no end of its own.

`Animator` animations, animated skins and style transitions already stay quiet on a hidden widget.
Ticks are the last part of the library that does not.

## Goals

- A hidden bar, counter, crosshair, switch or refresh spinner costs no frames and lets the app rest.
- Shown again, each looks as it does today.
- Existing widgets of apps, and `onTick` handlers, behave exactly as before. Some use ticks as a timer.

Not a goal: any change to what a visible widget does.

## Approaches

1. **Jump to the end while hidden.** Small, but a results screen that sets a score and then appears would
   no longer count up. Rejected.
2. **Quiet ticks for every hidden widget.** No new API, but it breaks apps that use a tick as a timer on a
   hidden widget. Rejected.
3. **The widget says so itself (chosen).** The default stays as it is; the library's own widgets opt in,
   and so can an app's.

## Design

One new protected virtual on `Widget`:

```cpp
/// Whether this widget needs its ticks while it is not drawn (hidden, or an ancestor is, or scaled
/// to nothing). true (default): it ticks and asks for frames wherever it is. Return false when
/// tick only moves what is seen: while it is not drawn it then asks for no frame and does not wake
/// the app. It still ticks in the updates that run for other reasons, and dt covers the time
/// between. Asked often: keep it cheap, and run no user code.
virtual bool ticksWhenHidden() const { return true; }
```

For a widget that is not drawn and returns false:

- its tick runs in every update that happens anyway, but asks for no redraw;
- `Context::timeUntilNextTimer` leaves it out, also while it sleeps (`sleepTicking`);
- being shown already asks for a frame, so it goes on from there. As today, time passes while it is
  hidden: an animation that would have ended by then is at its end.

A widget at opacity 0, playing its exit, or outside the window counts as drawn, as everywhere else.

Who opts in:

| Widget | Returns |
|---|---|
| `ValueBar`, `Counter`, `Crosshair` | false |
| `Switch` | false, unless the app set an `onTick` handler on it |
| `ScrollArea` | false while only the refresh spinner runs; true for a running scroll or an `onTick` handler |

Setting a new value on a hidden `ValueBar`, `Counter` or `Crosshair`, or flipping a hidden `Switch`, also
asks for no frame by itself. Today each change costs one.

**One visible difference:** `displayedValue()`, `displayedText()` and `displayedSpread()` of a hidden widget
can stay at an older value while the app rests, until the next update. `value()` is right at once, as today.

## Examples and docs

- The dashboard's charts opt in, if their ticks only move what is seen.
- The animation guide gets a short part on it; the release notes name the new function and the difference above.

## Testing

Written first; each fails without the change:

- each of the five widgets, hidden itself, by its parent, and scaled to nothing: no redraw, no wake-up;
- shown again midway and after the end: the right picture on the first frame;
- a value set and then shown in the same handler still animates;
- a value changed several times while hidden, with a rest between, ends right;
- a widget that does not opt in, and an `onTick` handler on a hidden widget, tick as before;
- a hidden bar that is waiting out its delay does not wake the app;
- no allocation in a steady frame, and the HUD benchmark within 5 %.

## Risk and compatibility

Low. One added virtual with today's behaviour as its default. An app class that already has a function
named `ticksWhenHidden` would need to rename it.
