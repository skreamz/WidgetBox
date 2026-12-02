# Accessibility: screen readers

Layer 4e makes WidgetBox apps usable with a screen reader: TalkBack on Android and VoiceOver on iOS. Every built-in widget describes itself, and the native module turns those descriptions into what each platform's screen reader reads. Desktop screen readers (Narrator, VoiceOver on macOS, Orca) come in Layer 4f; on the desktop today the model exists, but no bridge consumes it.

WidgetBox does not depend on any one rendering backend, and the core takes no OS calls: the model (`<widgetbox/accessibility.hpp>`) is pure data and logic, and only the native module (`widgetbox::native`) talks to the platform. A `wb::App` wires everything; an embedded host adds two lines (section 10).

Everything costs nothing until a screen reader is on (section 8).

## 1. The model

Each widget describes itself into an `AccessInfo`:

| Field | What it is |
|---|---|
| `role` | An `AccessRole`: `Button`, `Checkbox`, `Slider`, `TextField`, `List`, `ListItem`, `Table`, `Cell`, `Tab`, `Dialog`, `Status` and so on. It is separate from `wb::Role`, which the widgets' own logic reads. |
| `name`, `description`, `value` | What is spoken: the label, the hint (by default the tooltip), and the current value as text. |
| `range` | An optional `AccessRange {min, max, now, step}` for sliders, progress bars and spin buttons. |
| `states` | `AccessStates`, a struct of flags: `disabled`, `focusable`, `focused`, `checkable`, `checked`, `mixed`, `selectable`, `selected`, `expandable`, `expanded`, `readOnly`, `modal`, `password`, `multiline`. |
| `actions` | `AccessActions`, a set of `AccessAction`: `Activate`, `Increment`, `Decrement`, `ScrollForward`, `ScrollBackward`, `Expand`, `Collapse`, `SetText`, `SetSelection`, `Focus`, `ShowMenu`, `Dismiss`. |
| `live` | `AccessLive::Off`, `Polite` or `Assertive` (section 6). |
| `selectionStart`, `selectionEnd` | UTF-8 byte offsets into `value` (a text field's anchor and caret; the anchor may come after the caret). -1 when there is none. |
| `rowCount`, `columnCount`, `rowIndex`, `columnIndex`, `level` | Collection positions; -1 when unknown. |

While a bridge is installed and a screen reader is active, the Context keeps an `AccessTree`: one root per shown OS window (role `Window`, named by the window title), built from the widgets' descriptions. Its rules (the full list is the `AccessTree` comment in `accessibility.hpp`):

- A hidden, undrawn or removed widget is left out with its subtree, and so is one marked `setAccessibilityHidden(true)` (section 5).
- While a modal dialog is up, only its modal region is in the tree. The toasts above it stay. A world screen's tree (section 7) follows its own window's modal, not the host window's: a modal open in the host does not hide a world screen hanging under it.
- A node's rect is its box clipped by every clipping ancestor (a `ScrollArea`, a view) and by the window. A widget scrolled out of view stays in the tree, so a swipe still reaches it, but its rect is empty, so touch exploration never finds it under a toolbar or header above the scrolled area.
- A widget that describes itself as `Generic` with no name, no actions and no parts is not a node: its children join its parent. Layout containers (`Column`, `Row`, `Spacer`) vanish this way.
- The overlay's children (popups, menus, toasts, dialogs) follow the root's, in z-order.

At the end of each `Context::update()` the tree is compared with the last one, and the bridge gets one batch of `AccessEvent`s: `TreeChanged`, `NodeChanged`, `ValueChanged`, `FocusChanged`, `Announcement` and `ScreenChanged`. A screen reader's request comes back through `Context::requestAccessibilityAction(AccessNodeId, AccessAction, AccessArgs)`, which posts it: it runs in the next `update()`, inside a `DispatchGuard`, and does what the same action does by hand (the same signals, the same number of times). The tree's rules are checked again when it runs: an action whose widget was hidden, or left outside its window's modal region (a dialog opened in between), since the request does nothing.

### Naming your widgets

The built-in widgets name themselves from what they show: a `Button` or `Checkbox` from its text, a `TextField` from its label or placeholder, a `PropertyGrid` row's editor from its row. A widget that shows no text of its own needs a name from you: a `Slider`, a `NumberField` beside a `Label`, a `ListView`, `TreeView`, `GridView` or `ScrollArea`, a `TextEdit`, an icon-only button. These overrides apply after the widget's own description:

```cpp
volume.setAccessibleName("Music volume");
avatar.setAccessibleDescription("Double tap to change your picture");
canvas.setAccessibleRole(wb::AccessRole::Group);   // std::nullopt restores the widget's own
```

An empty string, or `std::nullopt` for the role, clears the override. A `TableView`'s node is its body: name it with `table.body().setAccessibleName("Servers")`.

A few built-ins give themselves a fallback name when they have none, because they are focusable or dismissible: a `TabBar` is "Tabs", a `ScreenStack` takes its top screen's name (else "Screens"), a `PropertyGrid` is "Properties", a `Menu` takes the text of what opened it (else "Menu"), and an unnamed `Popup` takes its anchor's name (a `Dropdown`'s list is named as the `Dropdown`). A derived name is the other widget's `setAccessibleName`, else its `label()`, else its described name. A `ColorPicker`'s fields and a `FileDialog`'s fields and lists name themselves too, and the code editor's popups are "Completions", "Signature" and "Hover".

`WIDGETBOX_APP_A11Y_CHECK=1` (section 11) lists every focusable or actionable node of a `wb::App` that has no name.

## 2. A custom widget

A custom widget overrides two protected virtuals of `Widget`:

```cpp
virtual void describeAccessibility(AccessInfo& out) const;
virtual bool performAccessibilityAction(AccessAction action, const AccessArgs& args);
```

`describeAccessibility` fills `out`, which arrives reset (its strings keep their capacity, so assigning into them does not allocate once they have grown). The default gives the role `defaultAccessRole(role())`, the name `label()`, the description `tooltip()`, the states `disabled`, `focusable`, `focused` and `checked`, and the actions `Activate` and `Focus` when `focusable()`, and `ShowMenu` with a context menu. An override usually calls the base first. It must change nothing.

`performAccessibilityAction` runs inside a dispatch scope and may run user code. The default: `Activate` calls `activate()` when `enabled()`, `Focus` calls `focus()`, `ShowMenu` opens the context menu, anything else returns false. Return whether the action did anything.

A worked example, a five-star rating a screen reader adjusts like a slider:

```cpp
#include <algorithm>
#include <string>

#include <widgetbox/accessibility.hpp>
#include <widgetbox/widget.hpp>

class StarRating : public wb::Widget {
public:
    int stars() const { return stars_; }
    void setStars(int n) {
        n = std::clamp(n, 0, 5);
        if (n == stars_) return;
        stars_ = n;
        invalidatePaint();  // a repaint describes the window again at the next flush
        changed.emit(n);
    }
    bool focusable() const override { return true; }
    bool handleEvent(const wb::Event& e) override;  // Left and Right call setStars, as below

    wb::Signal<int> changed;

protected:
    void describeAccessibility(wb::AccessInfo& out) const override {
        wb::Widget::describeAccessibility(out);  // label() as the name, focusable, focused, ...
        out.role = wb::AccessRole::Slider;
        if (out.name.empty()) out.name = "Rating";
        out.range = wb::AccessRange{0, 5, static_cast<double>(stars_), 1};
        out.value = std::to_string(stars_) + " of 5 stars";
        out.actions.remove(wb::AccessAction::Activate);  // activate() does nothing here
        if (enabled()) {
            if (stars_ < 5) out.actions.add(wb::AccessAction::Increment);
            if (stars_ > 0) out.actions.add(wb::AccessAction::Decrement);
        }
    }
    // What Right and Left do: the same call, so the same signal.
    bool performAccessibilityAction(wb::AccessAction a, const wb::AccessArgs& args) override {
        if (a == wb::AccessAction::Increment || a == wb::AccessAction::Decrement) {
            if (!enabled()) return false;
            setStars(stars_ + (a == wb::AccessAction::Increment ? 1 : -1));
            return true;
        }
        return wb::Widget::performAccessibilityAction(a, args);
    }

private:
    int stars_ = 0;
};
```

On Android this is an `android.widget.SeekBar` that TalkBack adjusts through its scroll actions (`Increment` and `Decrement`); on iOS an adjustable element that VoiceOver adjusts by swiping up and down.

**When the description changes.** A window is described again at the next flush when a redraw was requested since the last one, when its modal or focused widget changed, or when one of its widgets called `notifyAccessibilityChanged()`. Most state changes repaint anyway. Call `notifyAccessibilityChanged()` when a description depends on something that does not repaint (the `selectable` state after a selection-mode change, a world screen's rects after a camera-only move). It only sets a flag.

## 3. Parts and virtual rows

A widget whose items are not widgets (a tab bar's tabs, a splitter's handles, a list's rows) describes them as **accessibility parts**. Node part `i + 1` of a widget is its part `i`; part 0 is the widget itself (`AccessNodeId{widget, part}`, where `widget` is the widget's `serial()`).

```cpp
// A segmented control: one Radio per segment.
int accessibilityPartCount() const override { return static_cast<int>(segments_.size()); }
void describeAccessibilityPart(int i, wb::AccessInfo& out) const override {
    out.role = wb::AccessRole::Radio;
    out.name = segments_[static_cast<std::size_t>(i)];
    out.states.checkable = true;
    out.states.checked = i == current_;
    if (enabled()) out.actions.add(wb::AccessAction::Activate);
}
wb::Rect accessibilityPartRect(int i) const override { return segmentRect(i); }  // this widget's frame
bool performAccessibilityPartAction(int i, wb::AccessAction a, const wb::AccessArgs&) override {
    if (a != wb::AccessAction::Activate || !enabled()) return false;
    select(i);  // what a click does
    return true;
}
```

The rest of the part API, all `Widget` virtuals:

- **The part limit.** `accessibilityPartLimit()` (default: the count) bounds every part call: the part virtuals are only ever called with `0 <= index < limit`, checked when the call is made. A platform id kept after the parts shrank is rejected, and an action on a part gone since it was requested is a no-op.
- **The first part.** `accessibilityFirstPart()` (default 0): the tree builds the parts `[first, first + count)`, clipped to `[0, limit)`. `AccessTree::node(id)` describes any other part below the limit on demand and keeps it until the next flush.
- **Virtual rows.** A virtualised view identifies its parts by absolute row index, so a row keeps its node id while the view scrolls: the limit is its full row count, and the first part and the count are its realised rows. `ItemView` (lists, trees, grids, tables) does this: a 100 000-row list reports `rowCount` 100 000 and builds nodes only for its bound rows; an off-screen row is described from the model on demand, never by binding a widget.
- **Nesting.** `accessibilityPartParent(i)` returns the part that holds part `i` (a table row holding its cells), or -1 for the widget. It must be below `i`.
- **Parts replacing children.** With `accessibilityHidesChildren()` true, the child widgets are skipped (a view's recycled row widgets), except the descendants `accessibilityPartOfChild(child)` maps to a built part: they join that part with their own descriptions (a `Checkbox` delegate in a table cell sits under its cell).

A view subclass does not override the part virtuals. `ItemView` has row hooks instead: `describeAccessibilityRow(index, out)` and `performAccessibilityRowAction(index, action, args)` (call the base first), and for cells `accessibilityCells()`, `describeAccessibilityCell(index, cell, out)` and `accessibilityCellRect(index, cell)`. A row is named by `itemText(i)`, the model's column-0 text: an icon grid's model should return a name per item (the game UI's inventory returns the item's name, or "Empty"). The rows are described on every repaint, through `ItemView::itemTextInto` and the model's `textInto(row, column, out)` (`ListModel` and `TreeModel`): the built-in models assign into `out`, so an unchanged row allocates nothing. A model of your own that overrides only `text` still works, at the cost of one string per row and repaint; override `textInto` with an `out.assign(...)` to make it free.

A row's actions are `Activate` and `Focus` (and a tree row's `Expand` or `Collapse`). It has no `ScrollForward` or `ScrollBackward`, even when it is partly out of view: TalkBack's and VoiceOver's scroll gestures on a row go to the view, which pages.

## 4. Built-in widgets in brief

Each widget's header documents its description under "Accessibility". In short:

- Text and buttons: `Label` is `Text`; `Button`, `ToolButton`, `TouchButton` are `Button` with `Activate`; `Checkbox` and `Radio` are checkable (`mixed` while indeterminate).
- Ranges: `Slider` (`Increment`/`Decrement`, the arrow keys' step), `ProgressBar` ("NN%", or "busy" while indeterminate), `NumberField` (`SpinButton`), `ValueBar` ("NN%"), a `Splitter`'s handles (`Slider` parts, "NN%"), the colour picker's area and strips.
- Text: `TextField` exposes its text and selection, with `SetText` (one undo step, as a paste) and `SetSelection`; a password field exposes no text. `NumberField` and `ComboBox` commit a `SetText` as Enter does, but do not submit (`submitted` is not emitted). `TextEdit` is a `TextArea` with the whole document as its value.
- Choices: `Dropdown` and `ComboBox` (`Expand` while closed, `Collapse` while open), `TabBar` (a `Tab` part per tab), menus (`MenuItem`, `Expand` on a submenu item).
- Containers: `Dialog` (`modal`, `Dismiss` as Escape), `Popup` and `Menu` (`Dismiss`), `ScreenStack` (`Dismiss` pops, as back), `DockPanel`, `PropertyGrid` rows (`Expand`/`Collapse`), `ScrollArea` (`ScrollForward`/`ScrollBackward` while it can page).
- Views: section 3. A tree's rows are `TreeItem`s with `level`, `Expand` and `Collapse`; a table's rows hold `Cell` parts, and its header has a `ColumnHeader` part per column.
- Game widgets: `Minimap` ("Map") and `Compass` speak the heading; `Counter` its displayed text; `ButtonPrompt` its prompt; `VirtualStick` is a named group with no actions.

## 5. Hiding decorative subtrees

`setAccessibilityHidden(true)` removes a widget and its whole subtree from the tree: decoration, or a duplicate of something already described.

```cpp
logo.setAccessibilityHidden(true);
```

`Crosshair` and `TransientLayer` are hidden by default (their constructors set it; call `setAccessibilityHidden(false)` to show them again). A `TransientLayer`'s damage numbers and floating texts are paint, never nodes: announce what matters instead (section 6). An `Image` with no name and no action is decoration and is left out without a call; `setAccessibleName` makes it an `Image` node. The touch selection handles and edit bar are hidden too: a screen reader's touches explore rather than drag, and it edits text through `SetText`, `SetSelection` and its own clipboard actions.

## 6. Live regions and `announce`

A node with `info.live` set to `AccessLive::Polite` or `Assertive` is a live region: when it appears in a window already described, or its name or value changes, the bridge also gets an `Announcement` of its name and value joined by ". ". A `Toast` is a polite `Status` node, so a toast is spoken when it shows. In a custom widget:

```cpp
out.role = wb::AccessRole::Status;
out.live = wb::AccessLive::Polite;
```

For something with no node, announce it:

```cpp
ctx.announce("Level complete");                         // Polite by default
ctx.announce("Low health", wb::AccessLive::Assertive);
```

`Context::announce(std::string text, AccessLive live = AccessLive::Polite)` queues the text for the next flush. With no tree (no screen reader) it is dropped, at no cost. Android speaks an announcement through `announceForAccessibility`; iOS posts `UIAccessibilityAnnouncementNotification`. Neither bridge passes the `live` level of an `announce` call on in 4e: Polite and Assertive announcements are spoken the same way. A live-region node is different: on Android it gets `ACCESSIBILITY_LIVE_REGION_POLITE` or `ASSERTIVE` from its `live`.

## 7. World screens

A `WorldScreen` (a UI drawn into a texture on a 3D surface, [HUD guide](hud.md) section 6) has no OS window. Its tree hangs under an OS window's root, as a `Group` named by its title, before that window's own children. Give it the projection from its UI rectangles to the host window, so a reader's touch exploration finds its nodes:

```cpp
screen.setAccessibilityProjection(app.window().id(), [&](wb::Rect ui) -> std::optional<wb::Rect> {
    // The same projection the host uses to aim pointerMove's uv, rect corners through the
    // camera into the host window's layout units; nullopt when the rect is off screen.
    return projectUiRectToWindow(ui);
});
```

`WorldScreen::setAccessibilityProjection(WindowId host, std::function<std::optional<Rect>(Rect uiRect)> project)`:

- With a projection whose `host` is an OS window of the Context, the screen hangs under that window and every node rect is projected each time the tree is built. `nullopt` means off screen: the node stays, navigable by swipe, with an empty rect.
- Without one (an empty function), or when `host` is not an OS window, it hangs under the first OS window of `Context::windows()`, with empty rects: navigable by swipe, not by touch.
- With no OS window at all, the screen's window keeps a root of its own.

The projection runs on the host thread while the tree is built, inside a dispatch scope. It must not throw (an exception is caught, the node gets an empty rect, and the error is rethrown by the next `update()`), must not create or destroy windows or the screen, and must change no widget. Rects are projected again whenever the tree is built: on any repaint, or after `screen.content().notifyAccessibilityChanged()`, which you call when only the camera moved.

WidgetBox does not know your camera, so the uv-to-screen projection is yours to supply; the `widgetbox_game_ui` terminal and the `widgetbox_hud_demo` World tab show the pattern.

## 8. Cost

- **Zero while inactive.** With no bridge, or a bridge whose screen reader is off, there is no tree, no description, no allocation and no per-frame work: one null check in `update()` and one in `~Widget`. A still window with nothing focused has `needsRedraw() == false` and no timer, with or without a bridge.
- **Nothing is described while nothing changes.** Any repaint anywhere in the Context (a caret blink included) re-describes every window at the next flush; without one, a window is re-described only after its own `notifyAccessibilityChanged()`, or a change of its modal or focused widget. The descriptions are compared with the stored ones: a frame that changes no description allocates nothing (names derived from another widget, such as a popup's from its anchor, included; so are the rows of the built-in views and models, a table's cells and a `PropertyGrid`'s rows, section 3), and the bridge is called only when there are events. A custom `describeAccessibility` keeps this by assigning into `out` (`out.name = label()`, `out.value.assign(...)`), never by moving a freshly built string into it.
- **The value throttle.** A node's `ValueChanged` is sent at most once every 0.5 s of `Context::time()`: a change inside that window is held and sent when it ends (a one-shot timer wakes the host for it). A `NodeChanged` replaces a held value, since the bridge reads the whole node again. A health bar draining every frame costs one event per half second.
- **`TextEdit` copies only on change.** Its value is the whole document. It keeps a copy keyed by the document's id and revision, stamped with a number unique to that copy (`AccessInfo::valueRevision`, from `Widget::accessibilityValueStamp`). Describing an unchanged document again compares integers only: the tree's stored description already holds that stamp, so the text is neither copied into it nor compared byte by byte. After an edit it costs O(bytes) once: the copy out of the document, the copy into the tree's description and one comparison with the previous value. The kept copy holds the document's size in memory once a reader has described the editor.
- **Any accessibility service turns the tree on (Android).** The Android bridge reports a reader as active while `AccessibilityManager.isEnabled()`, which is true for any enabled accessibility service (a password manager's autofill, a switch-access or automation service), not only TalkBack. With such a service on, the tree is kept and described on every repaint, a small battery cost (the per-frame cost above) for users who run no screen reader. It is kept that way because the `uiautomator` CI step reads the tree through the same path.
- **The HUD with a reader.** The reference HUD (the Layer 3f budget scene) allocates nothing per frame with a screen reader active (`tests/alloc/test_alloc_access.cpp`). The non-gating bench (`tests/bench/hud_bench.cpp`, 600 frames on `build-ci-default`, three runs) measured a mean of 75.3 to 76.0 us per frame without a reader and 78.5 to 82.8 us with one: a reader adds roughly 3 to 8 us per frame, inside the 1 ms budget. The tail varies between runs (one run's p99 was 125.8 us against 76.6 us; a later run's 80.6 us).

## 9. What each platform gets

### Android (TalkBack)

The bridge publishes an immutable snapshot of each window's tree at every flush (pixel rects, stable virtual ids). `WidgetBoxSurface`, a subclass of SDL's surface (through SDL's own `createSDLSurface` hook; SDL is not patched), returns `WidgetBoxAccessibility`, an `AccessibilityNodeProvider`, once the native side has started (`WidgetBoxNative.start`); before that it returns the default provider. The UI thread only reads the snapshot and posts actions. Each node's class name, from `androidClassName(AccessRole)`:

| `AccessRole` | `className` |
|---|---|
| `Button` | `android.widget.Button` |
| `Checkbox` | `android.widget.CheckBox` |
| `Radio` | `android.widget.RadioButton` |
| `Slider` | `android.widget.SeekBar` |
| `SpinButton`, `TextField`, `TextArea` | `android.widget.EditText` |
| `ProgressBar` | `android.widget.ProgressBar` |
| `ComboBox` | `android.widget.Spinner` |
| `List`, `Tree` | `android.widget.ListView` |
| `Grid`, `Table` | `android.widget.GridView` |
| `Image` | `android.widget.ImageView` |
| `ScrollArea` | `android.widget.ScrollView` |
| `Text`, `Status`, `Alert`, `Tooltip` | `android.widget.TextView` |
| `TabList` | `android.widget.TabWidget` |
| `Group`, `Dialog`, `Window`, `Toolbar`, `Menu`, `MenuBar`, `TabPanel` | `android.view.ViewGroup` |
| **Unmapped:** `Generic`, `ListItem`, `TreeItem`, `Row`, `Cell`, `ColumnHeader`, `Tab`, `MenuItem`, `Separator`, `Splitter` | `android.view.View` |

The actions map to the legacy `ACTION_*` constants: `Activate` to CLICK, `ShowMenu` to LONG_CLICK, `Focus` to FOCUS, `Increment` and `ScrollForward` to SCROLL_FORWARD, `Decrement` and `ScrollBackward` to SCROLL_BACKWARD, and `Expand`, `Collapse`, `Dismiss`, `SetText` and `SetSelection` one to one. A SCROLL_FORWARD on a node that has `Increment` but no `ScrollForward` increments. A CLICK (TalkBack's double tap) on a node that has `Focus` but no `Activate` (a text field) focuses it, as iOS's double tap does. A live node's own `Announcement` is not passed on: the node carries its live region, which TalkBack speaks itself, so it is not spoken twice (`Context::announce` is spoken as before). The text roles get `setEditable(!readOnly)` and their text and selection (converted to UTF-16); a `ColumnHeader` is a heading (API 28+); ranges become `RangeInfo` (an unbounded `NumberField` reaches Java as plus or minus `FLT_MAX`); collection fields become `CollectionInfo` and `CollectionItemInfo`. Window-root events name the host view, so TalkBack's cache follows a tree that changes.

### iOS (VoiceOver)

The bridge sets the SDL view's `accessibilityElements` to one `UIAccessibilityElement` per node, in reading order, and keeps an element while its node lives, so VoiceOver keeps its place. Structural containers (a node with children whose role is `Window`, `Group`, `List`, `Tree`, `Table`, `Grid`, `TabList`, `TabPanel`, `Toolbar`, `Menu`, `MenuBar`, `Dialog` or `ScrollArea`, and is not a part) are collapsed: their children are elements, they are not. Each element's traits, from `iosTraits(const AccessInfo&)`:

| Trait | From |
|---|---|
| `button` | `Button`, `Checkbox`, `Radio`, `Tab`, `MenuItem`, `ComboBox` |
| `staticText` | `Text`, `Status`, `Alert`, `Tooltip` |
| `image` | `Image` |
| `updatesFrequently` | `ProgressBar` |
| `tabBar` | `TabList` |
| `header` | `ColumnHeader` |
| `adjustable` | any node with `Increment` or `Decrement` (a `Slider`, a `SpinButton`) |
| `selected` | `states.selected`, or a checkable node that is checked |
| `notEnabled` | `states.disabled` |
| **Unmapped** (no trait of their own): `Generic`, `Group`, `Slider` and `SpinButton` (adjustable from their actions), `TextField`, `TextArea`, `List`, `ListItem`, `Tree`, `TreeItem`, `Table`, `Row`, `Cell`, `Grid`, `TabPanel`, `Menu`, `MenuBar`, `Toolbar`, `Separator`, `Dialog`, `ScrollArea`, `Splitter`, `Window`; `keyboardKey` is never set | |

An element's value is `info.value`, or, for a node with only a range, its place in the range as "NN%". A double tap runs `Activate`, else `Focus`. The three-finger scroll gesture runs `ScrollForward` or `ScrollBackward` on the element or its nearest ancestor that has it, and the two-finger escape (Z) runs `Dismiss` the same way. `Expand`, `Collapse` and `ShowMenu` are custom actions (the rotor's Actions), the element's own and its collapsed containers', each named "Menu", "Expand" or "Collapse" (a container's prefixed by its name when it has one: "Files: Menu"). After an increment or decrement VoiceOver speaks the new value.

### Other platforms

`native::Platform::accessibility()` returns null on Windows, macOS and Linux in 4e: no bridge, no tree, no cost. Desktop bridges are Layer 4f.

## 10. Wiring it up

**`wb::App`** installs the native module's bridge while it is constructed and detaches it before the native `Platform` goes. Nothing to do. An app that sets its own bridge afterwards replaces it (and clears it itself).

**An embedded host** that runs its own loop (the [embedding guide](embedding-sdl3.md)) creates the native module, attaches its window, then installs the bridge:

```cpp
wb::native::Platform native(ctx);
native.setWake(platform.wakeHook());
native.attach(mainWindow, nativeWindowOf(hostWindow));     // the host's NativeWindow handles
ctx.setAccessibilityBridge(native.accessibility());         // null where there is none: harmless
// each iteration, after the events and before ctx.update(dt):
native.poll();                                              // the reader's state and its actions
// before destroying `native`:
ctx.setAccessibilityBridge(nullptr);
```

The bridge lives as long as the `Platform`: clear it from the Context first, as with `setHaptics(nullptr)`. A host that never calls `poll()` never learns that a screen reader is on, so it never builds a tree.

**A custom bridge** (a test, a remote inspector) implements `AccessibilityBridge::accessibilityEvents(AccessTree& tree, std::span<const AccessEvent> events)` and tells the Context a reader is active:

```cpp
ctx.setAccessibilityBridge(&myBridge);
ctx.setScreenReaderActive(true);
```

The callback runs on the host thread at the end of `update()`, inside a `DispatchGuard`. It must not change widgets; the tree and the event texts are valid only during the call. `ctx.accessibilityTree()` is the tree between updates (`windows()`, `root(w)`, `node(id)`, `hitTest(w, point)`, `focus()`).

## 11. Debugging

**The dump.** `ctx.dumpAccessibilityTree(windowId)` returns the window's tree as text, one node per line: the indent, the role, the name in quotes, the value, then the states.

```
Window "Data views"
  Splitter ""
    Slider "Splitter handle 1" value="20%"
    Tree "Folders" [focusable]
    Toolbar ""
      ComboBox "View" value="Grid" [focusable focused expandable]
      Slider "Thumbnail size" value="96" [focusable]
```

It works without a screen reader: with no tree active it describes the window into a temporary one. It is for debugging; it allocates.

**The example walk.** `WIDGETBOX_APP_A11Y_CHECK=1` makes `wb::App` install an internal bridge with the reader active, walk every window's tree at each flush that has events and once more at the end (after the smoke iterations, or when `iterate()` first returns false), and log each focusable or actionable node without a name, or with the role `Generic`, once:

```
wb::App: a11y: Slider at Window "Data views" > Splitter[0] > Toolbar[3] > Slider[1] has no name
```

The path is each node from the window's root: its role, then its name in quotes, or `[i]`, its index among its parent's children, when it has none. A failure makes the exit code 3. Every example's smoke test sets it, so CI fails on a nameless control in an example. Run your own app with it set to check yours.

## 12. Known limits in 4e

- **iOS: collapsed containers' names are not spoken.** A dialog's title and a named group's label are lost, because containers are not elements (their children are). Their actions are reachable (custom actions, prefixed by the container's name).
- **iOS: duplicate "Menu" custom actions.** When an element and an unnamed collapsed ancestor both offer `ShowMenu`, the rotor's Actions list "Menu" twice, with nothing to tell them apart (the element's comes first). Name the container (`setAccessibleName`) to get "<name>: Menu".
- **iOS: VoiceOver focus does not follow keyboard focus.** A widget focused by the app is not where VoiceOver's cursor goes.
- **iOS: no character navigation in text fields.** The elements do not implement `UITextInput`: VoiceOver reads the text and can activate the field, but cannot move by character or word inside it.
- **Android API 26 to 29: the values of non-text nodes are silent.** A `ComboBox`'s choice, for example, is not spoken unless `RangeInfo` covers it (`stateDescription` arrived in API 30).
- **Table part ids shift when columns are shown or hidden.** A table row takes `1 + visible columns` parts, so a column's visibility change renumbers every part; a screen reader's cursor on a cell then moves.
- **Grid positions follow the current column count.** A `GridView` reports `rows = ceil(items / columns)` and each item's row and column from `columns()`, which changes with the view's width. On Android a collection with one count unknown reports 1 for that dimension, and a tree is not flagged hierarchical.
- **Delegate widgets inside views.** A row's or a cell's delegate widgets (a `Checkbox` in a cell) are nodes only while their row is bound (on screen, overscan included); a row described on demand has no children. Their rects are clipped to the view like the rows'.
- **iOS: no collection info.** VoiceOver is not told a list's or table's row and column counts, nor a row's or cell's position (`rowCount`, `columnCount`, `rowIndex`, `columnIndex` and `level` reach Android only): it does not say "row 3 of 40".
- **No "show on screen" action for a row.** A row a reader swipes to that is out of view stays out of view until the view is scrolled (Android's `ACTION_SHOW_ON_SCREEN` is not offered).
- **A world-screen projection must not throw.** Its exception is caught, the node gets an empty rect, and the error is deferred to the next `update()`.
- **Actions are queued until the next update.** `requestAccessibilityAction` returns whether the node exists and lists the action, not whether the action did anything: the action runs in the next `update()`. Android's `performAction` returns that early answer.
- **Desktop screen readers** are Layer 4f.
