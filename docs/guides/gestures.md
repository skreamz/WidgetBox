# Gestures

WidgetBox has gesture recognisers, the rules that decide who gets a touch when several things want it, platform gesture defaults, overscroll for scroll views and a haptics hook. Everything is opt-in: a widget with no recogniser routes, lays out and paints exactly as before, with the three differences in section 6 and section 7 (touch settings and overscroll on a `wb::App`).

Include `<widgetbox/gesture.hpp>` (the recognisers; `<widgetbox/widgets.hpp>` has it) and `<widgetbox/gesture_settings.hpp>` (the settings types).

## 1. Attaching recognisers

```cpp
auto& tap = card.addGesture<wb::TapRecognizer>();
tap.tapped.connect([](const wb::TapGesture& g) { /* g.pos */ });
```

`Widget::addGesture<R>()` constructs a recogniser, owns it and returns it. It lives exactly as long as the widget, or until `Widget::removeGesture`. A recogniser removed from its own signal is destroyed after the dispatch. Each has a `setEnabled`, and `setAcceptsMouse(true)` lets the mouse (button 0) reach it; by default only touch and pen do.

| Class | Signal and payload | Recognised when |
|---|---|---|
| `TapRecognizer` | `tapped(TapGesture{pos})` | the pointer goes up within `touchSlop` of its Down |
| `LongPressRecognizer` | `longPressed(LongPressGesture{state, pos})` | held `longPressSeconds` within `touchSlop`: Began, then Changed per Move, Ended at the Up. `setHaptic` (default Medium) |
| `DoubleTapRecognizer` | `doubleTapped(TapGesture{pos})` | a second Down within `doubleTapSeconds` of the first Up and `doubleTapSlop` of the first Down, no touch past `touchSlop`; Ended at the second Up |
| `PanRecognizer` | `panned(PanGesture{state, pos, translation, velocity, pointers})` | the centroid moves past `touchSlop` along an allowed axis. `setDirections(h, v)`, `setPointers(min, max)` |
| `SwipeRecognizer` | `swiped(SwipeGesture{direction, pos, velocity})` | a fast flick: at least `kMinSpeed` (500 units/s) and `kMinDistance` (30) along its dominant axis |
| `PinchRecognizer` | `pinched(PinchGesture{state, focus, scale, velocity})` | two fingers whose span changes past `touchSlop` |
| `RotateRecognizer` | `rotated(RotateGesture{state, focus, degrees, velocity})` | two fingers turning past `kSlopDegrees` (0.1 radians, about 5.73 degrees) |

A discrete recogniser (tap, double tap, swipe) goes Possible to Ended or Failed. A continuous one (long press, pan, pinch, rotate) goes Possible, Began, Changed (many times), then Ended or Cancelled. Failing, and losing to another recogniser, is silent. A recogniser goes back to Possible when its last pointer ends.

**Positions are in the frame `handleEvent` receives.** For an untransformed widget that is window-relative layout units, not relative to the widget's top-left. Under render transforms (rotation, scale) the position is mapped through `Widget::mapFromWindow`, as `handleEvent` positions are. A tap on a card at (100, 50) with the card placed at (40, 30) reports `pos` `{100, 50}`. Subtract `widget->bounds()` yourself for a local point.

**Details worth knowing.**
- `PanGesture::translation` is the centroid's travel since the Down, 1:1 (the slop is not subtracted), and stays continuous when a finger joins or leaves; `Ended`'s includes the Up's position. `velocity` uses ScrollArea's fling formula. It is set on every state.
- `PinchGesture::scale` is cumulative from 1 since the pinch began (span now over span when the second finger landed), not a per-notification factor. Zoom by `scale / lastScale`, and reset `lastScale` at Began:

  ```cpp
  // map is a MapView, the app's own widget type (zoomBy is its own). The recogniser lives as
  // long as map, so the handler may hold map by reference; the last scale is held by value.
  auto last = std::make_shared<float>(1.f);
  map.addGesture<wb::PinchRecognizer>().pinched.connect([&map, last](const wb::PinchGesture& g) {
      if (g.state == wb::GestureState::Began) *last = 1;
      if (g.state == wb::GestureState::Cancelled || !(g.scale > 0)) return;
      map.zoomBy(g.scale / *last);
      *last = g.scale;
  });
  ```
- `RotateGesture::degrees` is clockwise-positive on screen (y down), and `velocity` is in degrees per second. Degrees match `RenderTransform::rotate`, so `setRenderTransform({.rotate = start + g.degrees})` turns a widget with the fingers.
- Up to `kMaxGesturePointers` (5) pointers are tracked per recogniser.

## 2. Who wins: the arbitration rules

Each window has one arena, created at the first Down that reaches a recogniser. Eight rules decide every conflict. Each has an example.

1. **Order.** A Down is dispatched to widgets first, then the recognisers join. A Move, Up or Cancel of a tracked pointer is offered to its recognisers before it is dispatched, innermost first (path order from the hit target up, attach order within a widget). The built-ins (rule 7) take their place in that order.
   *Example:* a `PanRecognizer` on a map inside a page with its own pan: the map's sees each Move first.
2. **Winning.** A recogniser wins its pointers when it begins (continuous) or recognises (discrete). Every other recogniser tracking any of those pointers fails, unless the two are linked with `recognizeWith`. Widgets holding a won pointer (the capturer, bubbling widgets, a drag press, ScrollArea tracks) get one Cancel, so a button pressed under a long press does not click. From then on the pointer's events go to the winners only, until its Up or Cancel.
   *Example:* a long press on a card that holds a pressed `Button` cancels the button's press.
3. **Waiting.** `a.requireToFail(b)`: when `a` would win while `b` is still Possible, `a` waits. It wins when `b` fails and fails when `b` wins.
4. **Tap and double tap.** A tap beside a double tap on one widget waits (section 3).
5. **Controls keep their clicks.** Tap and double tap fail at the Down when the hit target is a focusable, enabled widget strictly inside their widget. Long press, pan, swipe, pinch and rotate do not yield.
   *Example:* a `Button` in a tappable card clicks and the card does not tap; a long press on the card still wins over the button, as on iOS and Android. A widget that consumes its Down in `handleEvent` (a `Slider`, a `TextField`) keeps its gesture entirely: no recogniser above it sees that pointer.
6. **Fingers.**
   - A pointer joining a Possible recogniser that already has `maxPointers()` pointers fails it. With the default of 1, a second finger fails a one-finger gesture that has not begun.
   - A begun recogniser at its maximum ignores extra pointers.
   - A pointer that gives a Possible recogniser with `minPointers() >= 2` enough pointers makes every `ScrollArea` from its widget up to the root forget those pointers. *Example:* a pinch in a scroll view: two fingers on the pinchable widget never scroll it or its ancestors. Only recognisers with `minPointers() >= 2` do this: a second finger on a plain one-finger recogniser fails it, but a `ScrollArea` still pans its own finger past its slop, exactly as before.
   - A `PanRecognizer` and a `PinchRecognizer` (or `RotateRecognizer`) on the same widget are linked with `recognizeWith` automatically, whichever was added first: a second finger landing during a begun pan starts the pinch and the pan goes on, as in a map app. Across widgets, and for a `ScrollArea`'s own pan, the link is yours to make.
7. **The built-ins.**
   - A `ScrollArea` whose touch pan would start at this Move takes its turn at its depth: recognisers outside it are not offered that Move, and its capture claims the pointer, which fails every recogniser tracking it. So an inner pan beats its ScrollArea, a ScrollArea beats an outer pan along its axis, and an outer pan along an axis the ScrollArea cannot scroll beats it (a horizontal pager over vertical lists).
   - A **capture move** (a widget's `capturePointer` of a tracked pointer, including a capturer re-capturing its own press) or a **drag start** claims the pointer the same way. A capture during the Down's own dispatch claims nothing: the recognisers join after it.
   - A Down on a flinging ScrollArea hits the ScrollArea itself, so only recognisers on it and above join: the tap that stops a fling clicks nothing, for child recognisers too.
   - A drag source whose press would start its drag at this Move, and a drag-enabled item view whose touch row drag would start at it (a finger held for the long-press delay, then moved past the slop), take their turn the same way. *Example:* a drag-enabled list inside a horizontal pager keeps its row drag sideways; a quick sideways drag still pages. A turn can pass with no action when the built-in then declines the Move: the recognisers lose that one Move's timing, not its travel, which is measured from the Down.
   - A long press whose widget strictly contains the source of a pending drag press (a drag source, or a drag-enabled item view's row drag) fails at its deadline: the inner drag wins. A long press on the source itself, or inside it, wins and drops the press.
   - `VirtualStick` and `TouchButton` consume their Down, so no recogniser above sees that finger; `TouchControls`' empty space passes the pointer through. *Example (game UI):* the stick and the look camera work at once with two fingers.
   - A `WorldScreen`'s window has its own arena; its injected pointers are ordinary events.
8. **Stopping.** A platform Cancel, a Down for a pointer id that is still tracked, and `Context::suspend()` notify Cancelled to a begun recogniser and fail the others. A widget hidden, disabled, moved to another window, removed or left outside a new modal stops its recognisers silently, and a pointer they had won is ignored until its Up. When that widget is a finger's hit target, the recognisers tracking the finger on its ancestors stop too. `suspend()` also forgets every pointer, won ones included (a platform may never deliver their Up), so nothing stays tracked across a background trip.

**From a disabled widget.** A disabled widget takes no press, and neither does anything around or under it: a tap there clicks nothing, a hold opens no menu, and no recogniser, drag source or `handleEvent` on its ancestors hears of the finger. A finger or pen that went down there is dead until it lifts: wherever it slides, onto an enabled widget or into another window, and even if the widget is enabled meanwhile, no widget gets its Moves, its Up or its Cancel. (A mouse that was pressed there is heard where it goes, as one with no button down.) Only scrolling goes on. A touch drag that starts there scrolls the nearest enabled `ScrollArea` around it that can scroll that way (so also a `ListView`, `TreeView`, `TableView`, `GridView` or `TextEdit`), just as one from an enabled widget does, with its fling, its overscroll and its pull to refresh. A recogniser between the two does not compete for it: a card with a `PanRecognizer` does not pan from its disabled button, and the list around the card scrolls. The wheel over a disabled widget scrolls the same areas. A disabled `ScrollArea` does not scroll; the enabled one around it does.

An enabled widget between the two cannot keep the finger from the area, since it is not asked: a card or canvas that consumes every press, so that a drag from its enabled parts scrolls nothing, scrolls its `ScrollArea` from a disabled part. An overlay of yours that must shield a `ScrollArea` lies beside it, not inside it. The one exception is the library's own overlay inside a scrolling widget: the find bar of a `TextEdit` shields the text from a finger, its disabled parts included. The wheel over any part of it scrolls the text.

## 3. Waiting: `requireToFail`

```cpp
auto& single = page.addGesture<wb::TapRecognizer>();
auto& pair = otherWidget.addGesture<wb::DoubleTapRecognizer>();
single.requireToFail(pair);   // across widgets the link is yours
```

A tap and a double tap attached to the same widget are linked automatically, whichever was added first: the tap waits. A lone tap fires at once, at its Up. A tap beside a double tap fires at the double-tap deadline (`doubleTapSeconds` after its Up) or at the next Down in the window that does not join that double tap (before that Down is dispatched, when it lands outside the widget), whichever comes first. **A waiting tap is never lost**: it is resolved by the deadline, by the double tap's failure, or by the next Down. A waiting recogniser with no pointers left keeps no pointer, and an idle window with recognisers has nothing scheduled (`Context::timeUntilNextTimer()` is `nullopt`).

## 4. Simultaneous recognition: `recognizeWith`

`a.recognizeWith(b)` is symmetric: both may win one pointer, so neither fails the other when it begins. A map with pinch and rotate:

```cpp
auto& pinch = map.addGesture<wb::PinchRecognizer>();
auto& rotate = map.addGesture<wb::RotateRecognizer>();
pinch.recognizeWith(rotate);
```

Pan with pinch (or rotate) on one widget needs no call; section 2, rule 6.

## 5. Custom recognisers

Derive from `GestureRecognizer` and override the protected hooks. A recogniser is created by `Widget::addGesture<R>()`, so it needs a default constructor.

```cpp
class TwoFingerTap final : public wb::GestureRecognizer {
public:
    wb::Signal<> tapped;
protected:
    int minPointers() const override { return 2; }
    int maxPointers() const override { return 2; }
    void pointerMoved(const Pointer& p) override {
        const wb::Vec2 d = p.pos - p.start;
        const float slop = settings().touchSlop;
        if (d.x * d.x + d.y * d.y > slop * slop) fail();
    }
    // The lifting pointer is still in pointers() here, so the first Up of two fingers sees 2.
    void pointerUp(const Pointer&) override {
        if (state() != wb::GestureState::Possible) return;
        if (pointerCount() == 2 && now() - std::min(pointers()[0].downTime, pointers()[1].downTime) < 0.3)
            recognize();
        else
            fail();
    }
    void notify(wb::GestureState s) override { if (s == wb::GestureState::Ended) tapped.emit(); }
};
```

- `pointerDown`, `pointerMoved` and `pointerUp` see a `Pointer{id, type, start, pos, downTime}` that is in `pointers()` during the call, including in `pointerUp`: `pointerCount()` still counts the lifting finger, so the first Up of two fingers sees 2.
- `recognize()` (discrete) and `begin()` (continuous) win, or wait if a `requireToFail` recogniser is Possible. Then `change()`, `end()` and `fail()` (a begun recogniser is Cancelled instead).
- `setDeadline(seconds)` and `clearDeadline()` use `Context::addTimer`; `deadlinePassed()` runs when due. `settings()` and `now()` read the Context's settings and clock.
- `sequenceReset()` clears per-sequence state when the recogniser returns to Possible. `yieldsToControls()` opts into rule 5.
- `notify(state)` is where you emit your signal; `state()` is already the new state.

## 6. Platform defaults

`GestureSettings` is Context state (`Context::gestureSettings()`, `setGestureSettings()`). `Context::setPlatform` copies `PlatformBackend::gestureDefaults()` in when the platform answers and `setGestureSettings` was never called: code always wins. `wb::sdl3::Platform` answers with these constants (they are not OS queries; reading the OS for them is still open):

| Platform | longPressSeconds | doubleTapSeconds | touchSlop | doubleTapSlop | overscroll |
|---|---|---|---|---|---|
| Bare Context | 0.5 | 0.3 | 8 | 16 | Off |
| Android | 0.4 | 0.3 | 8 | 100 | Stretch |
| iOS | 0.5 | 0.35 | 10 | 32 | Bounce |
| Windows, macOS, Linux | 0.5 | 0.5 | 8 | 16 | Bounce |

`haptics` is true everywhere. The recognisers read these. So do the existing touch long-press paths (a drag source, a tab bar drag, a table header, an item view's row drag) and `ScrollArea`'s pan slop, so on a `wb::App` they follow the platform. A bare `Context` keeps 0.5 s and 8. `Context::doubleClickInterval` (`PointerEvent::clicks`, the click counter) is separate and unchanged.

## 7. Overscroll

`Style::overscroll` is `Platform` (the default: `GestureSettings::overscroll`, where `Platform` inside the settings means Off), `Off`, `Bounce` or `Stretch`. In a theme file: `overscroll: platform | none | bounce | stretch`. An unknown word is an Error, as for every keyword property: the file is rejected and the last good theme stays. No built-in rule sets it.

Only a touch pan, and a fling that reaches an edge, overscroll, and only along an axis that scrolls and overflows. The wheel, keys, thumb drags, reveals, `scrollToChild` and `setScrollOffset` never do, and they snap a live overscroll to 0. Desktop mouse behaviour does not change. `scrollOffset()` stays inside `[0, content - viewport]`; the excess is `overscroll()` in signed layout units (negative past the start). The scrollbar thumb does not move during overscroll. An overscroll alone emits no `scrolled`.

- **Pull** is UIKit's rubber band: for a finger excess `x` on an axis of extent `d`, `o = (1 - 1 / (x * kOverscrollResistance / d + 1)) * d`, with `kOverscrollResistance = 0.55`, and `|o|` at most `kOverscrollMaxFraction = 0.5` of the extent.
- **Release.** Lifting on an overscrolled axis springs back from rest: no fling. The spring is critically damped on the fling's timer, `o(t) = (o0 + (v0 + w * o0) * t) * e^(-w * t)` with `w = kOverscrollSpring = 12` per second. A fling that reaches an edge hands its remaining velocity to the spring (from `o0 = 0`), so the bounce does not fight the fling. It ends when `|o| < kOverscrollRest` (0.5) and the speed is below the fling stop speed.
- **A touch during the bounce catches it.** `flinging()` is true while the spring runs, so a Down stops it and the tap clicks nothing, like a tap on a fling. A new pan continues from the current offset with no jump. `stopFling()` snaps the overscroll to 0.
- **Bounce** moves the children by the overscroll (so hit-testing follows). **Stretch** is paint only: it scales the children along the axis about the pulled edge by `1 + kStretchRatio * |o| / d` (`kStretchRatio = 0.25`), through the protected `Widget::childrenPaintTransform()`. **Hit-testing ignores the stretch**; the finger that pulls is captured anyway.
- Subclasses that place their content (`ItemView`, `GridView`, `TextEdit`) go by `placementOffset()`, which includes the bounce. `contentBox()` is where the content stands with it, from the right in a right-to-left layout.

## 8. Haptics

`HapticsBackend` (`<widgetbox/backend.hpp>`) has one method, `perform(HapticFeedback)`, with `Selection`, `Light`, `Medium` and `Heavy`. Attach one with `Context::setHaptics`; it is separate from `PlatformBackend` so a host with its own platform backend can still add one. `Context::haptic(f)` does nothing without a backend or with `GestureSettings::haptics` false, and swallows a throw.

Built-in uses: a long press that opens a menu or selects text (Medium, section 9), a recognised long press (Medium, per recogniser through `setHaptic`, `nullopt` for none), a touch drag start (Medium) and a stepped `Slider` dragged by touch across a step (Selection). The mouse never ticks. A touch selection handle also ticks Selection when it is grabbed and at each caret stop it moves to. `wb::App` installs `native::Platform::haptics()` wherever it is built with the native module; it performs them for real on Android, iOS and macOS and does nothing elsewhere ([mobile guide](mobile.md), section 18); a bare `Context` or another host installs its own backend.

## 9. Long press: context menus and text

A touch long press opens a widget's context menu, starts text selection, and emits a widget's `secondaryClicked` (see "Activation signals" at the end of this section). This is not a recogniser: the window arms one hold per finger, using the `GestureSettings` long-press time and touch slop.

**What arms a hold.** A touch (never mouse or pen) button-0 Down that is not swallowed by a popup's light dismiss. After the Down is dispatched, the window walks from the hit target up to the root, stopping at the modal region's edge. At each widget, in order: if `acceptsTouchHold(point)` is true, a **handler** hold arms on it and the walk stops; otherwise if `contextMenuFor(target, point)` returns a menu that would open, a **menu** hold arms; a null menu stops the walk with no hold; otherwise, if the widget has no context menu, or one that would not open (a menu that is not in this window's overlay, say), takes activation (`interactive()` or `isFocusable()`) and its `secondaryClicked` has a connection at the Down, a **secondary-click** hold arms on it and the walk stops. So at one widget `acceptsTouchHold` wins first and its context menu second; an inner widget's secondary-click hold wins over an ancestor's menu or `acceptsTouchHold`. A slot connected while the finger is already held misses that press: the hold was decided at the Down. Two more conditions: a Down while another finger is held arms nothing, and a hold arms only while the finger's capture is still the target or one of its ancestors, so a menu-bar dropdown that a touch opened is never replaced. A Down taken by a built-in continuous drag control arms nothing either: a `Slider`, a `Splitter` handle, a `ColorPicker` area or strip, a `VirtualStick` or `TouchButton`, and an unfocused `NumberField` or a `DragLabel` (their scrub press). Held still and then dragged, these keep dragging instead of opening an ancestor's menu (a `PropertyGrid` row's, say). A click-type target such as a `Button` keeps the hold: the ancestor's menu opens and the button does not click. There is no public opt-out for a custom drag widget yet.

The walk calls `acceptsTouchHold` and `contextMenuFor` at every touch Down that reaches them and again at the deadline (and at the Up of a hold waiting for its drag press, below). `contextMenuFor` is also asked by the touch-selection edit bar, to decide whether it shows More and to open that menu; this can happen while a scroll moves the bar. Neither hook may run user code or have side effects.

**What disarms it** (silently): the finger's Up or Cancel before the deadline; a Move more than `touchSlop` from the Down (for a menu hold already past its deadline and waiting for a drag press, more than `max(touchSlop, kLongPressSlop)`, so a Move between the two neither drops the menu nor starts the drag); any other pointer's Down in the window; the arena claiming the finger or a recogniser winning it (a `ScrollArea` pan, a drag start); the target or handler being hidden, disabled, removed, moved to another window or left outside a new modal; `Context::suspend()`.

**At the deadline**, in this order:

1. A `LongPressRecognizer` tracking the finger (Possible or Began): the hold disarms. The app's long press wins.
2. **Handler hold:** every pending touch drag on the path is dropped; the finger is claimed (the arena and each enclosing `ScrollArea` forget it); its capture moves to the handler (the old capturer gets a Cancel, so the release is no click); a Medium haptic; then `touchHeld(e)`. The handler gets the finger's later Moves, its Up or its Cancel.
3. **Secondary-click hold:** the owner is resolved again (nothing happens if the walk now finds another owner). If a drag press of the finger is pending (`setDragSource`, an item view's row drag, a `TabBar` or `TableHeader` drag), **the drag wins**: nothing fires, a hold then a move drags, and a lift clicks as usual. Otherwise the finger is claimed, its capturer and that capturer's ancestors get one Cancel and its remaining events are ignored until its Up (so the release clicks nothing), a Medium haptic plays, and `secondaryClicked` is emitted, once, with the finger's last position within the slop, while the finger is still down.
4. **Menu hold, with a drag source pressed by the finger** (an item view's row drag, a `TabBar` or `TableHeader` touch long-press drag, any pending drag press): no menu yet. A drag source with a menu drags on hold-then-move and opens the menu on hold-then-lift: if the finger moves past the slop the drag starts as usual; if it lifts first, the menu opens at the Up's position.
5. **Menu hold:** the menu is resolved again; if none would open now, nothing happens and the Up clicks as usual. Otherwise the finger is claimed and its capture dropped (its remaining events are ignored until its Up), a Medium haptic plays, `touchContextPress(point)` runs on every widget from the target up to the menu's owner, and the menu opens. Lifting activates no item; the menu is used by a new tap.

**Recognisers and the hold share a finger** by the first rule above: a `LongPressRecognizer` that is still tracking the finger always wins the deadline, and the hold never fires on a finger a recogniser or a pan has already won.

### The three virtuals

`Widget` has three protected virtuals, all with do-nothing defaults:

- `bool acceptsTouchHold(Vec2 point) const`: `point` is in this widget's frame. Return true to take the hold. No user code and no side effects: it is asked at every touch Down.
- `void touchHeld(const PointerEvent& e)`: called at the deadline on the innermost widget that accepted. `e` is the finger's last event in this widget's frame. The widget owns the finger from here.
- `void touchContextPress(Vec2 point)`: called on the menu path, before the menu opens, on every widget from the target up to the menu's owner. Do here what a secondary press does in `handleEvent` (`ItemView` selects the pressed row, `TextEdit` puts its caret). User code may run.

A custom widget that wants its own hold:

```cpp
#include <variant>

#include "widgetbox/widget.hpp"

// A pad whose knob is grabbed by a touch held still on it, then dragged.
class Pad : public wb::Widget {
public:
    Pad() { setHitTestVisible(true); }
    wb::Vec2 knob() const { return knob_; }

protected:
    bool acceptsTouchHold(wb::Vec2 p) const override { return knobRect().contains(p); }
    void touchHeld(const wb::PointerEvent& e) override {
        grabbed_ = true;
        knob_ = e.pos;
        invalidatePaint();
    }
    // The finger's later Moves, its Up or its Cancel end up here.
    bool handleEvent(const wb::Event& e) override {
        const auto* p = std::get_if<wb::PointerEvent>(&e);
        if (!p || !grabbed_) return false;
        if (p->action == wb::PointerAction::Move) knob_ = p->pos;
        if (p->action == wb::PointerAction::Up || p->action == wb::PointerAction::Cancel) grabbed_ = false;
        invalidatePaint();
        return true;
    }

private:
    wb::Rect knobRect() const { return {knob_.x - 16, knob_.y - 16, 32, 32}; }
    wb::Vec2 knob_{32, 32};
    bool grabbed_ = false;
};
```

`TextField`, `TextEdit` and `CodeEditor` use this for [touch selection](mobile.md#14-touch-selection). A field or editor that cannot take focus (`focusable()` false, such as a read-only log) does not take the hold, and the field's or editor's own edit menu does not open on a hold either (a context click still opens it), so a resting finger still pans it; an ancestor's menu still opens. An unfocused `NumberField` arms no hold at all, even under an ancestor's context menu: held still and then dragged, it still scrubs. A focused one selects like a `TextField`.

### Activation signals

A plain `Widget` can be clicked without a subclass. `setInteractive(true)` makes it focusable and gives it the three activation signals:

- `activated`: a primary click completing on it (Down, then Up inside it, the same pointer captured throughout), Enter or Space (not their repeats) or gamepad A while it holds the window focus or a player's focus, and the accessibility `Activate` action. It fires after the `activate()` virtual, so a `Button` emits `clicked` first and then `activated`.
- `doubleClicked(Vec2)`: the second Down of a double click (`PointerEvent::clicks == 2`), mouse, pen or touch. Both clicks of the pair still emit `activated`; a third click emits nothing here.
- `secondaryClicked(Vec2)`: the right button released inside the widget where it was pressed (also when another button of the chord is still held), or a touch long press as above. A context menu takes the right click instead: the menu opens on the Down and takes the press, so no `secondaryClicked` follows.

Widgets that already take input emit all three without `setInteractive`: every widget whose `isFocusable()` is true, such as `Button` and its kinds, `Checkbox`, `Radio`, `Dropdown`, `Slider`, `TextField`, `TextEdit`, the item views, `MenuItem`, `TabBar` and `ToolButton`. A non-interactive, non-focusable widget emits nothing.

The positions are relative to the top-left of the widget's `bounds()` (its own frame less `bounds().x` and `bounds().y`), not the frame `handleEvent` receives. The pointer signals go to the widget the press hit: a hit-test visible child takes the press itself, so make decorations `setHitTestVisible(false)`. Only the touch long press walks up to an interactive ancestor. Each signal runs inside a dispatch scope, so a slot may remove its widget; a widget awaiting removal is not signalled.

`ItemView` (and so `ListView`, `TreeView`, `TableView`'s body and `GridView`) has its own `Signal<ItemKey> activated`, the row signal, which hides `Widget::activated`: `list.activated` is the row signal, and the base one is reached through `static_cast<wb::Widget&>(list).activated`. A subclass member of the same name hides the base the same way.

**A click that only focuses.** `setActivateOnClick(false)` keeps a primary click (mouse, pen or touch) from activating the widget: the press still focuses it, but the click neither calls `activate()` nor emits `activated`, so a `Button`'s `clicked` doesn't fire either. Enter, Space, gamepad A (the window's focus and a player's) and the accessibility `Activate` action still activate it, and `doubleClicked` and `secondaryClicked` are unchanged. Use it for a slot or a cell that a click selects and that the keyboard or a pad uses: `activated` then means "Enter, Space, A or a screen reader", and `doubleClicked` is the mouse's way to use it. `ItemView` rows already behave this way (a click selects the row; a double click, Enter or A emits the view's row `activated`), and the setting doesn't change them.

```cpp
auto& card = column.add<wb::Panel>();
card.setInteractive(true);
card.activated.connect([] { openItem(); });
card.secondaryClicked.connect([&card](wb::Vec2 p) { showActions(card, p); });
```

The `widgetbox_inventory` example's slots are interactive widgets with all three: a double click, a right click (or a touch long press), and Enter, Space or gamepad A use the item, while a single click only selects it (`setActivateOnClick(false)`). The `widgetbox_game_ui` example's equipment slots act on `activated` alone, so a click uses them.

## 10. Testing gestures

To test your app's taps, long presses, swipes and pinches, use `wb::TestDriver` ([testing guide](testing.md)). This section is for tests of a recogniser itself, which need each event.

Time is `Context::update(dt)`, never the wall clock, so a test counts frames and seconds. The recogniser tests (`tests/core/test_gestures.cpp`) use two small helpers:

```cpp
void touch(wb::Context& ctx, wb::Window& win, wb::PointerAction a, wb::Vec2 p, std::uint64_t id = 1,
           wb::PointerType t = wb::PointerType::Touch, int button = 0) {
    ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p, button, id});
    ctx.update(0);
}
void hold(wb::Context& ctx, double seconds) { ctx.update(seconds); }
```

A long press is `touch(Down)`, `hold(0.49)` (nothing yet), `hold(0.02)` (Began). A double tap is Down, Up, `hold(0.1)`, Down, Up. Two fingers use ids 1 and 2. Set the settings with `ctx.setGestureSettings` to pin thresholds, and attach a `HapticsBackend` double to count feedback. Positions in the events are window-relative, as in section 1.

See also: [phones guide](mobile.md), [testing guide](testing.md), [accessibility guide](accessibility.md), [theming guide](theming.md) and [packaging guide](packaging.md).
