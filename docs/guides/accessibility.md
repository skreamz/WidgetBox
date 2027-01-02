# Accessibility: screen readers

WidgetBox apps are usable with a screen reader: TalkBack on Android and VoiceOver on iOS. Every built-in widget describes itself, and the native module turns those descriptions into what each platform's screen reader reads. The desktop screen readers are supported too: Narrator and NVDA on Windows (UI Automation), VoiceOver on macOS (NSAccessibility) and Orca on Linux (AT-SPI).

WidgetBox does not depend on any one rendering backend, and the core takes no OS calls: the model (`<widgetbox/accessibility.hpp>`) is pure data and logic, and only the native module (`widgetbox::native`) talks to the platform. A `wb::App` wires everything; an embedded host adds two lines (section 10).

Everything costs nothing until a screen reader is on (section 8).

## 1. The model

Each widget describes itself into an `AccessInfo`:

| Field | What it is |
|---|---|
| `role` | An `AccessRole`: `Button`, `Checkbox`, `Slider`, `TextField`, `List`, `ListItem`, `Table`, `Cell`, `Tab`, `Dialog`, `Status`, `Heading`, `Link` and so on. It is separate from `wb::Role`, which the widgets' own logic reads. |
| `name`, `description`, `value` | What is spoken: the label, the hint (by default the tooltip), and the current value as text. |
| `range` | An optional `AccessRange {min, max, now, step}` for sliders, progress bars and spin buttons. |
| `states` | `AccessStates`, a struct of flags: `disabled`, `focusable`, `focused`, `checkable`, `checked`, `mixed`, `selectable`, `selected`, `expandable`, `expanded`, `readOnly`, `modal`, `password`, `multiline`, `invalid` (an invalid reason or `WidgetState::Invalid`). |
| `actions` | `AccessActions`, a set of `AccessAction`: `Activate`, `Increment`, `Decrement`, `ScrollForward`, `ScrollBackward`, `Expand`, `Collapse`, `SetText`, `SetSelection`, `Focus`, `ShowMenu`, `Dismiss`, `Refresh` (reload the node's content, as a pull to refresh does; appended in batch 9), `Edit` (open the in-place editor of a row or cell, section 4; appended in batch 10). |
| `editText` | The text a `SetText` replaces, only where that is neither `value` nor the row's or cell's name (a model's `editText`). UIA and macOS report it as the node's value; it is not spoken after the name, as `value` is. On Android and AT-SPI such a node does not offer `SetText`, and refuses one asked for before it came to show more. AT-SPI announces the change as the state `editable`. |
| `maxLength` | The most characters the user may leave in a text field, counted as the user sees them; -1, the default, for no limit. Android has a field for it. Elsewhere the bridge ends the description with it ("At most 12 characters"), so don't write it there yourself. |
| `live` | `AccessLive::Off`, `Polite` or `Assertive` (section 6). |
| `selectionStart`, `selectionEnd` | UTF-8 byte offsets into `value` (a text field's anchor and caret; the anchor may come after the caret). -1 when there is none. |
| `rowCount`, `columnCount`, `rowIndex`, `columnIndex`, `level` | Collection positions; -1 when unknown. `level` is a `TreeItem`'s depth, or a `Heading`'s level from 1 to 9. |
| `labeledBy` | The `AccessNodeId` of the label that gave the name (`setLabeledBy`, below), unset without one. |

While a bridge is installed and a screen reader is active, the Context keeps an `AccessTree`: one root per shown OS window (role `Window`, named by the window title), built from the widgets' descriptions. Its rules (the full list is the `AccessTree` comment in `accessibility.hpp`):

- A hidden, undrawn or removed widget is left out with its subtree, and so is one marked `setAccessibilityHidden(true)` (section 5).
- While a modal dialog is up, only its modal region is in the tree. The toasts above it stay. A world screen's tree (section 7) follows its own window's modal, not the host window's: a modal open in the host does not hide a world screen hanging under it.
- A node's rect is its box clipped by every clipping ancestor (a `ScrollArea`, a view) and by the window. A widget scrolled out of view stays in the tree, so a swipe still reaches it, but its rect is empty, so touch exploration never finds it under a toolbar or header above the scrolled area.
- A widget that describes itself as `Generic` with no name, no actions and no parts is not a node: its children join its parent. Layout containers (`Column`, `Row`, `Spacer`) vanish this way.
- The overlay's children (popups, menus, toasts, dialogs) follow the root's, in z-order.

At the end of each `Context::update()` the tree is compared with the last one, and the bridge gets one batch of `AccessEvent`s: `TreeChanged`, `NodeChanged`, `ValueChanged`, `FocusChanged`, `Announcement` and `ScreenChanged`. A screen reader's request comes back through `Context::requestAccessibilityAction(AccessNodeId, AccessAction, AccessArgs)`, which posts it: it runs in the next `update()`, inside a `DispatchGuard`, and does what the same action does by hand (the same signals, the same number of times). The tree's rules are checked again when it runs: an action whose widget was hidden, or left outside its window's modal region (a dialog opened in between), since the request does nothing. An action on a row or cell of a list, tree, grid or table reaches the row and column it was asked for, wherever they are by then, and does nothing when they are gone or hidden. So does one on a tab, a table header's section, a calendar's day and a splitter's handle: it stays on the tab, the column, the date and the two panes. A request on such a part is refused (false) while the parts have changed (a row was inserted, a tab moved, the calendar shows another month) and the tree has not described them yet; the next `update()` does. A bridge of your own that queues actions, or keeps nodes from an older tree, passes the `AccessNode::partsChange` it read as a fourth argument, and the request is then also refused when the parts changed since that read. The built-in bridges that work from a snapshot (Android, Windows, Linux) do.

### Naming your widgets

The built-in widgets name themselves from what they show: a `Button` or `Checkbox` from its text, a `TextField` from its label or placeholder, a `PropertyGrid` row's editor from its row. A widget that shows no text of its own needs a name from you: a `Slider`, a `NumberField` beside a `Label`, a `ListView`, `TreeView`, `GridView` or `ScrollArea`, a `TextEdit`, an icon-only button. These overrides apply after the widget's own description:

```cpp
volume.setAccessibleName("Music volume");
avatar.setAccessibleDescription("Double tap to change your picture");
canvas.setAccessibleRole(wb::AccessRole::Group);   // std::nullopt restores the widget's own
```

An empty string, or `std::nullopt` for the role, clears the override. A `TableView`'s node is its body: name it with `table.body().setAccessibleName("Servers")`.

Readers let their users jump from heading to heading, so make the titles of a page and of its sections headings:

```cpp
title.setAccessibleHeading(1);      // the page's title
soundTitle.setAccessibleHeading(2); // 1 to 9; 0 makes it a plain Label again
```

It is meant for a `Label`: the widget's role becomes `Heading`, and its name, value and actions stay. A `Button` still clicks, but is no longer called a button. A role set with `setAccessibleRole` wins over it. Set the level with this call and not `setAccessibleRole(Heading)`, which gives none: Windows tells a heading only by its level. Android and iOS have no levels. A row of a list, tree or table is no widget, so it cannot be a heading, but a `Label` its delegate shows can; the view uses that `Label` again for other rows, so set or clear the level each time the delegate binds. A `Dialog`'s title is a heading without a call (section 4).

A text that leads elsewhere is a link: `readMore.setAccessibleRole(wb::AccessRole::Link)`, on a `Button` or another widget that can be activated. The reader then offers `Activate`, as it does on the button; a `Label` with that role is called a link and does nothing.

Where the name is already on screen, in a `Label` beside the control, link the two instead of copying the text:

```cpp
auto& title = form.add<wb::Label>("Music volume");
auto& volume = form.add<wb::Slider>(0.0f, 1.0f, 0.8f);
volume.setLabeledBy(&title);
```

The control's name is then the label's, read each time the control is described, so it follows a changed or translated text. It wins over the control's own `label()` and text; `setAccessibleName` on the control wins over it, and a label with an empty name leaves the control its own. One label may name several controls, and `setLabeledBy(nullptr)` or destroying the label ends the link. For a `TableView` link its body, as above: `table.body().setLabeledBy(&title)`. The link is for names only: a click on the label does not focus the control. A `DragLabel` links its `NumberField` by itself, unless you set another label.

A screen reader is also told which node the label is, where the platform has such a relation (section 9). It is not when the label did not give the name, or has no node in the control's window (it is hidden, or in another window): the control then has the name alone.

A few built-ins give themselves a fallback name when they have none, because they are focusable or dismissible: a `TabBar` is "Tabs", a `Calendar` is "Calendar", a `DateField`'s text field takes the DateField's name, however you gave it (else its own placeholder, else "Date"), and its button is "Choose date", a `TimeField` is "Time", a `ScreenStack` takes its top screen's name (else "Screens"), a `PropertyGrid` is "Properties", a `Menu` takes the text of what opened it (else "Menu"), and an unnamed `Popup` takes its anchor's name (a `Dropdown`'s list is named as the `Dropdown`). A derived name is the other widget's `setAccessibleName`, else its label's name (`setLabeledBy`), else its `label()`, else its described name. A `ColorPicker`'s fields and a `FileDialog`'s fields and lists name themselves too, and the code editor's popups are "Completions", "Signature" and "Hover". All of these are the English texts of `Context::strings`, where an app can translate them ([languages guide](languages.md)).

`WIDGETBOX_APP_A11Y_CHECK=1` (section 11) lists every focusable or actionable node of a `wb::App` that has no name.

## 2. A custom widget

A custom widget overrides two protected virtuals of `Widget`:

```cpp
virtual void describeAccessibility(AccessInfo& out) const;
virtual bool performAccessibilityAction(AccessAction action, const AccessArgs& args);
```

`describeAccessibility` fills `out`, which arrives reset (its strings keep their capacity, so assigning into them does not allocate once they have grown). The default gives the role `defaultAccessRole(role())`, the name `label()`, the description `tooltip()`, the states `disabled`, `focusable`, `focused` and `checked`, and the actions `Activate` and `Focus` when `isFocusable()` (`interactive()` or `focusable()`, or the `setFocusable` value when one is set), and `ShowMenu` with a context menu. An override usually calls the base first. It must change nothing.

`performAccessibilityAction` runs inside a dispatch scope and may run user code. The default: `Activate` calls `activate()` when `enabled()`, then emits `activated` (as a click does, see the [gestures guide](gestures.md#activation-signals)), `Focus` calls `focus()`, `ShowMenu` opens the context menu, anything else returns false. Return whether the action did anything.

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
- **Where a press reaches a part.** `accessibilityPartTakesPress(int index, Vec2 p, PointerType type)` (default: true) answers whether a press of the primary button, or a touch, at `p` goes to part `index` and not to something else your widget has there. `p` is a point of the part's rect, in the same frame. Override it when a part's rect also holds a thing that takes the press itself: a tab's close button, or a scroll bar over a row. The built-in views do. Only a `TestDriver` asks it, to press a part it found ([testing guide](testing.md)); what a screen reader is told does not depend on it. It need not look at child widgets, and it must change nothing and run no user code.
- **Parts replacing children.** With `accessibilityHidesChildren()` true, the child widgets are skipped (a view's recycled row widgets), except the descendants `accessibilityPartOfChild(child)` maps to a built part: they join that part with their own descriptions (a `Checkbox` delegate in a table cell sits under its cell).

A view subclass does not override the part virtuals. `ItemView` has row hooks instead: `describeAccessibilityRow(index, out)` and `performAccessibilityRowAction(index, action, args)` (call the base first), and for cells `accessibilityCells()`, `describeAccessibilityCell(index, cell, out)`, `accessibilityCellRect(index, cell)` and `performAccessibilityCellAction(index, cell, action, args)`. A row is named by `itemText(i)`, the model's column-0 text: an icon grid's model should return a name per item (the game UI's inventory returns the item's name, or "Empty"). The rows are described on every repaint, through `ItemView::itemTextInto` and the model's `textInto(row, column, out)` (`ListModel` and `TreeModel`): the built-in models assign into `out`, so an unchanged row allocates nothing. A model of your own that overrides only `text` still works, at the cost of one string per row and repaint; override `textInto` with an `out.assign(...)` to make it free. The views bind their rows through it too, so with it an update that scrolls a list, grid, table or tree allocates nothing. A subclass of `StringListModel` or `TreeStore` that overrides `text` needs its own `textInto` for that; it reads the stored text with `at()` or the base's `text`, not the base's `textInto`, which answers the subclass's own `text`.

A row's actions are `Activate` and `Focus`, a tree row's `Expand` or `Collapse`, and `SetText` and `Edit` where the row, or in a table the cell, can be edited (section 4). It has no `ScrollForward` or `ScrollBackward`, even when it is partly out of view: TalkBack's and VoiceOver's scroll gestures on a row go to the view, which pages.

## 4. Built-in widgets in brief

Each widget's header documents its description under "Accessibility". In short:

- Text and buttons: `Label` is `Text`; `Button`, `ToolButton`, `TouchButton` are `Button` with `Activate`; `Checkbox` and `Radio` are checkable (`mixed` while indeterminate); `Switch` is a checkable `Switch`.
- Ranges: `Slider` (`Increment`/`Decrement`, the arrow keys' step; its value is the number, or the text that `setValueText` makes of it, below), `TimeField` (one `SpinButton` whose value is the shown time, none while it is empty, and whose description names the current segment, and while the field has an invalid reason that too: "Hours. Before the earliest time 09:00"; `Increment`/`Decrement` step that segment, as Up and Down), `ProgressBar` ("NN%", or "busy" while indeterminate), `NumberField` (`SpinButton`; its suffix, such as "px", begins the description, as the value is the text that is edited), `ValueBar` ("NN%"), a `Splitter`'s handles (`Slider` parts, "NN%"), the colour picker's area and strips.
- Text: `TextField` exposes its text and selection, with `SetText` (one undo step, as a paste) and `SetSelection`; a password field exposes no text. A `SetText` is committed as by Enter (`TextField::committed`), but not submitted (`submitted` is not emitted). A field with a max length tells it, unless it is read-only (`maxLength`, section 1). `TextEdit` is a `TextArea` with the whole document as its value. A widget with an invalid reason (`Widget::setInvalidReason`: a TextField's text, a `DateField`'s unparsable date, a PropertyGrid editor's refused edit) gives the reason as its description, unless the app set its own with `setAccessibleDescription`, and has `states.invalid`: AT-SPI's INVALID_ENTRY state, macOS's AXInvalid ("true"), UIA's IsDataValidForForm false, Android's `setContentInvalid(true)`, and on iOS, which has no such trait, ", invalid" after the description, before the max length. When it changes, AT-SPI emits a StateChanged "invalid-entry" and Android sends its usual content-changed event for the node; macOS, UIA and iOS raise no event for it, so a reader sees the new state and description the next time it reads the node (on focus, or when it asks again). The parts of a description come in this order: the suffix of a `NumberField`, then your own description or else the invalid reason, then the max length.
- Choices: `Dropdown`, `ComboBox` and a `DateField`'s text field (`Expand` while closed, `Collapse` while open), `TabBar` (a `Tab` part per tab), `Calendar` (a `Grid` whose value is the selected date, with a `Cell` part per day named with its full date, selected and disabled where they apply; `Activate` on a cell is a click on it), menus (`MenuItem`, `Expand` on a submenu item). A disabled entry or tab has the state `disabled` and no `Activate`.
- Containers: `Dialog` (`modal`, `Dismiss` as Escape; its title is a `Heading` part of level 1, its first child, named by `title()` whatever the dialog is named, and there is none without a title; Windows leaves it out while it is also the dialog's name, section 9; so in a file dialog and those of `showMessage`, `confirm` and the `ask` functions), `Popup` and `Menu` (`Dismiss`), `ScreenStack` (`Dismiss` pops, as back), `DockPanel`, `PropertyGrid` rows (`Expand`/`Collapse`), `ScrollArea` (`ScrollForward`/`ScrollBackward` while it can page; `Refresh` while `setPullToRefresh` is on and no refresh runs: it emits `refreshRequested` and opens the refresh room, as a touch pull released past the threshold does, see the [layout guide](layout.md)).
- Views: section 3. A row that the model disables has the state `disabled`, and offers no action but a tree item's `Expand` or `Collapse`. A tree's rows are `TreeItem`s with `level`, `Expand` and `Collapse`; a table's rows hold `Cell` parts, and its header has a `ColumnHeader` part per column. In a view with `setEditable(true)`, a list's, tree's or grid's item and a table's cell that the model lets the user edit (`canEdit`) offer `SetText`: the text replaces the one an edit starts from (the model's `editText`, else what the row shows) and goes to `commitEdit` with no editor shown and no `editStarted` or `editEnded`, and a refusal changes nothing (the model's message is not announced). The text is one line, as in the editor: line breaks and tabs become spaces. If the same item or cell is open in the editor, a `SetText` the model accepts cancels that edit. The open editor is a `TextField` under its row, or its cell in a table. iOS has no such request, so VoiceOver there edits through the editor. So do Android and AT-SPI where the model's `editText` differs from what the row shows: a client there can read only the shown text ("Play  (Button)") and would send it back into the name, so the row offers no `SetText` or `EditableText`, and a request that was already on its way is dropped. The user edits such a row in place, in the editor, which a reader reads as a text field. Every row or cell that can be edited also offers `Edit`, on every platform but Windows: it calls `beginEdit`, as F2 does on the current row, so the editor opens and the reader's focus moves into it. `Edit` on the row or cell already being edited commits what was typed and opens it again.
- Game widgets: `Minimap` ("Map") and `Compass` speak the heading; `Counter` its displayed text; `ButtonPrompt` its prompt; `VirtualStick` is a named group with no actions.

**A spoken value for a slider.** A number alone may say little. Give the words for it:

```cpp
quality.setValueText([](float v) { return std::string(v < 1 ? "Low" : v < 2 ? "Medium" : "High"); });
```

The function runs when the slider is described, so it must not change the UI. When its words change for another reason than the value, such as a new language, set it again. On Windows a slider, like any widget with a range and a text for its value, has two patterns: RangeValue with the number and Value with the text. The other systems get the text as the value.

## 5. Hiding decorative subtrees

`setAccessibilityHidden(true)` removes a widget and its whole subtree from the tree: decoration, or a duplicate of something already described.

```cpp
logo.setAccessibilityHidden(true);
```

`Crosshair` and `TransientLayer` are hidden by default (their constructors set it; call `setAccessibilityHidden(false)` to show them again). A `TransientLayer`'s damage numbers and floating texts are paint, never nodes: announce what matters instead (section 6). An `Image` with no name and no action is decoration and is left out without a call; `setAccessibleName` makes it an `Image` node. The touch selection handles and edit bar are hidden too: a screen reader's touches explore rather than drag, and it edits text through `SetText`, `SetSelection` and its own clipboard actions.

## 6. Live regions and `announce`

A node with `info.live` set to `AccessLive::Polite` or `Assertive` is a live region: when it appears in a window already described, or its name or value changes, the bridge also gets an `Announcement` of its name and value joined by ". " (by a space after a name that ends in punctuation). A `Toast` is a polite `Status` node, so a toast is spoken when it shows. In a custom widget:

```cpp
out.role = wb::AccessRole::Status;
out.live = wb::AccessLive::Polite;
```

For something with no node, announce it:

```cpp
ctx.announce("Level complete");                         // Polite by default
ctx.announce("Low health", wb::AccessLive::Assertive);
```

`Context::announce(std::string text, AccessLive live = AccessLive::Polite)` queues the text for the next flush. With no tree (no screen reader) it is dropped, at no cost. Android speaks an announcement through `announceForAccessibility`; iOS posts `UIAccessibilityAnnouncementNotification`. Neither bridge passes the `live` level of an `announce` call on: Polite and Assertive announcements are spoken the same way. A live-region node is different: on Android it gets `ACCESSIBILITY_LIVE_REGION_POLITE` or `ASSERTIVE` from its `live`. On Windows a live node's announcement (the node appearing, or its name or value changing) is a `LiveRegionChanged` event on the node, which Narrator and NVDA answer by reading it, and an `announce` call is a UIA notification; Linux sends both as AT-SPI `Announcement`s, and macOS as `AnnouncementRequested`.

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
- **The HUD with a reader.** The reference HUD (the budget scene) allocates nothing per frame with a screen reader active (`tests/alloc/test_alloc_access.cpp`). The non-gating bench (`tests/bench/hud_bench.cpp`, 600 frames on `build-ci-default`, three runs) measured a mean of 75.3 to 76.0 us per frame without a reader and 78.5 to 82.8 us with one: a reader adds roughly 3 to 8 us per frame, inside the 1 ms budget. The tail varies between runs (one run's p99 was 125.8 us against 76.6 us; a later run's 80.6 us).

## 9. What each platform gets

The label link (`setLabeledBy`, section 1) reaches each platform as:

| Platform | The relation |
|---|---|
| Android | `AccessibilityNodeInfo.setLabeledBy`, the label's virtual view |
| iOS | none: the element has the label's text as its name |
| Windows | the `LabeledBy` property, the label's provider |
| macOS | `accessibilityTitleUIElement`, the label's element; none for a label that is a `Heading`, whose value is its level (the control still has the text as its name) |
| Linux | a `LABELLED_BY` relation in `GetRelationSet` |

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
| `Text`, `Status`, `Alert`, `Tooltip`, `Heading`, `Link` | `android.widget.TextView` |
| `TabList` | `android.widget.TabWidget` |
| `Group`, `Dialog`, `Window`, `Toolbar`, `Menu`, `MenuBar`, `TabPanel` | `android.view.ViewGroup` |
| `Switch` | `android.widget.Switch` |
| **Unmapped:** `Generic`, `ListItem`, `TreeItem`, `Row`, `Cell`, `ColumnHeader`, `Tab`, `MenuItem`, `Separator`, `Splitter` | `android.view.View` |

The actions map to the legacy `ACTION_*` constants: `Activate` to CLICK, `ShowMenu` to LONG_CLICK, `Focus` to FOCUS, `Increment` and `ScrollForward` to SCROLL_FORWARD, `Decrement` and `ScrollBackward` to SCROLL_BACKWARD, and `Expand`, `Collapse`, `Dismiss`, `SetText` and `SetSelection` one to one. `Refresh` has no Android action: it is a custom `AccessibilityAction` labelled "Refresh" in the app's language (TalkBack's actions menu), whose id is the bit `0x40000000`, which no legacy action uses. `Edit` is another, labelled "Edit" in the app's language too, with the bit `0x20000000`. A SCROLL_FORWARD on a node that has `Increment` but no `ScrollForward` increments. A CLICK (TalkBack's double tap) on a node that has `Focus` but no `Activate` (a text field) focuses it, as iOS's double tap does. A live node's own `Announcement` is not passed on: the node carries its live region, which TalkBack speaks itself, so it is not spoken twice (`Context::announce` is spoken as before). The text roles get `setEditable(!readOnly)` and their text and selection (converted to UTF-16); a `ColumnHeader` and a `Heading` are headings (`setHeading`, API 28+; Android has no levels); a `Link` has the role description "link" in the app's language, as Android has no class or flag for one; ranges become `RangeInfo` (an unbounded `NumberField` reaches Java as plus or minus `FLT_MAX`); collection fields become `CollectionInfo` and `CollectionItemInfo`. Window-root events name the host view, so TalkBack's cache follows a tree that changes.

### iOS (VoiceOver)

The bridge sets the SDL view's `accessibilityElements` to one `UIAccessibilityElement` per node, in reading order, and keeps an element while its node lives, so VoiceOver keeps its place. Structural containers (a node with children whose role is `Window`, `Group`, `List`, `Tree`, `Table`, `Grid`, `TabList`, `TabPanel`, `Toolbar`, `Menu`, `MenuBar`, `Dialog` or `ScrollArea`, and is not a part) are collapsed: their children are elements, they are not. Each element's traits, from `iosTraits(const AccessInfo&)`:

| Trait | From |
|---|---|
| `button` | `Button`, `Checkbox`, `Radio`, `Tab`, `MenuItem`, `ComboBox`, `Switch` |
| `toggleButton` | `Switch`: `UIAccessibilityTraitToggleButton` from iOS 17, which drops `selected` and reads the value "1" or "0"; before iOS 17 a Switch is a button, selected while on |
| `staticText` | `Text`, `Status`, `Alert`, `Tooltip` |
| `image` | `Image` |
| `updatesFrequently` | `ProgressBar` |
| `tabBar` | `TabList` |
| `header` | `ColumnHeader`, `Heading` (iOS has no levels) |
| `link` | `Link` |
| `adjustable` | any node with `Increment` or `Decrement` (a `Slider`, a `SpinButton`) |
| `selected` | `states.selected`, or a checkable node that is checked |
| `notEnabled` | `states.disabled` |
| **Unmapped** (no trait of their own): `Generic`, `Group`, `Slider` and `SpinButton` (adjustable from their actions), `TextField`, `TextArea`, `List`, `ListItem`, `Tree`, `TreeItem`, `Table`, `Row`, `Cell`, `Grid`, `TabPanel`, `Menu`, `MenuBar`, `Toolbar`, `Separator`, `Dialog`, `ScrollArea`, `Splitter`, `Window`; `keyboardKey` is never set | |

An element's value is `info.value`, or, for a node with only a range, its place in the range as "NN%". A double tap runs `Activate`, else `Focus`. The three-finger scroll gesture runs `ScrollForward` or `ScrollBackward` on the element or its nearest ancestor that has it (a sideways swipe goes the other way on an area that pages sideways and is laid out right to left, `info.scrollsFromRight`), and the two-finger escape (Z) runs `Dismiss` the same way. `Expand`, `Collapse`, `ShowMenu`, `Refresh` and `Edit` are custom actions (the rotor's Actions), the element's own and its collapsed containers', each named "Menu", "Expand", "Collapse", "Refresh" or "Edit" (a container's prefixed by its name when it has one: "Files: Menu"). After an increment or decrement VoiceOver speaks the new value.

### Desktop (Windows, macOS, Linux)

The Windows and Linux bridges read the same immutable snapshot of each window's tree that the Android bridge does. Their provider methods run on the OS's own threads (UIA's, and the AT-SPI bridge thread), never touch the `Context`, and post the actions a reader asks for, which the host's next `poll()` applies. The macOS bridge has no snapshot: VoiceOver asks on the main thread, which is the host thread on macOS, so its elements read the live tree there and call `Context::requestAccessibilityAction` directly (the action runs in the next `update()`). None of them builds anything or does per-frame work while no reader is active.

**What the bridges say themselves** is in the app's language too (`Context::setStrings`, keys starting with `access.`; [languages guide](languages.md)): the custom actions' names on Android, iOS and macOS, iOS's "invalid" and "Files: Menu", the localized control types on Windows and the localized role and action names on Linux, where the language given to `Strings::setLanguage` is also the tree's locale ("pt-BR" as `pt_BR`; empty while it is "en", as at the start). A snapshot keeps the table it was built with. After `setStrings` each window's root gets a `TreeChanged`, so a running reader asks again. Names that clients compare stay as they are: AT-SPI's `GetRoleName` and `GetName`, UIA's control types and automation ids, macOS's role constants.

**Windows (UI Automation).** `attach` subclasses the HWND with `SetWindowSubclass`; the subclass answers `WM_GETOBJECT` for `UiaRootObjectId` with a provider tree, and events are raised at flush time while UIA clients listen. The bridge's subclass sits in front of the window's original procedure, so the host's own window procedure cannot hide the tree. The failure is a layer installed after `attach`: a host subclass, or a `SetWindowLongPtr` replacement of the window procedure, in front of the bridge's. It must pass `WM_GETOBJECT` on, with `DefSubclassProc` (or `CallWindowProc` to the previous procedure for `SetWindowLongPtr`). Answering it itself, or calling `DefWindowProc` from it, skips the chain and hides the tree from every client. Narrator and NVDA both work through UIA. Attach each HWND once: attaching one HWND twice leaks the first reference (a known limit, section 12).

A dialog's title is no element of its own while it is also the dialog's name, as it is unless the app sets another with `setAccessibleName`: a reader may say the dialog's name when it opens and then the texts inside it, and so the title twice. A point on the title is then the dialog's. A title that differs from the name is a heading of level 1, and an open dialog's children change (a structure-changed event) when the two become equal or differ. A `Label` in the dialog with the same text always stays.

**macOS (NSAccessibility).** `attach` tags the `NSView`; its elements are `NSAccessibilityElement`s, read live from the tree on the host (main) thread, and notifications are posted at flush time. To learn that a client asked for the view's tree, the bridge wraps `accessibilityChildren` on the attached view's class (for SDL, SDL's own view class). The wrap is process-wide for that class, gated by the tag, and undone when the class's last view is detached. Hit testing and the focused element are answered by the same wrap.

**Linux (AT-SPI).** One thread per `Platform` serves the application over the accessibility bus. It loads `libdbus-1.so.3` with `dlopen` at run time: there is no build-time dependency and no D-Bus header in the library, and a system without libdbus simply has no bridge. The thread reads `org.a11y.Status` on the session bus; while `IsEnabled` or `ScreenReaderEnabled` is true (or `AT_SPI_BUS_ADDRESS` is set) it connects to the accessibility bus, embeds the application with the registry and answers `Accessible`, `Application`, `Component`, `Action`, `Value`, `Text` and `EditableText`. It blocks in `poll()` with no timeout and is woken by an `eventfd`.

**When a reader counts as active.**

| Platform | The reader is on | It goes off |
|---|---|---|
| Windows | `SPI_GETSCREENREADER` is set (read by `refresh()` and on `WM_SETTINGCHANGE`), or a client sends `WM_GETOBJECT` with `UiaRootObjectId` | `refresh()` or `WM_SETTINGCHANGE` finds `SPI_GETSCREENREADER` false and no UIA client listening (a query-activated reader stays while a client is connected) |
| macOS | `NSWorkspace.voiceOverEnabled` is true, or a client asks an attached view for `accessibilityChildren` | the flag goes from true to false |
| Linux | `org.a11y.Status` `ScreenReaderEnabled` is true, or any method call arrives on a node object | `ScreenReaderEnabled` goes from true to false |

No platform ever reports an initial "off": a reader that was never reported on is not reported off, so a host's startup `refresh()` and `poll()` leave a reader state it set itself alone (section 10).

The first query answers with the root only. The next flush publishes the whole tree and sends a structure-changed event, so a client sees the window first and its contents a moment later. A reader switched on by a query stays on after the query: on macOS until the VoiceOver flag next goes from true to false, on Windows until `refresh()` finds the flag false with no UIA client listening, on Linux until `ScreenReaderEnabled` goes from true to false. So on every desktop platform any accessibility client's first query turns the tree on (a window manager, a password manager, an automation tool) and keeps it on for a while. That costs the tree's upkeep in an app those tools walk, which is the price of not polling.

**Role tables.** These are generated from `src/native/access_map_desktop.cpp`; the file is the source of truth.

UI Automation (`uiaControlType`, `uiaLocalizedType`):

| AccessRole | UIA ControlType (id) | UIA localized type |
|---|---|---|
| `Generic` | Custom (50025) |  |
| `Group` | Group (50026) |  |
| `Text` | Text (50020) |  |
| `Button` | Button (50000) |  |
| `Checkbox` | CheckBox (50002) |  |
| `Radio` | RadioButton (50013) |  |
| `Slider` | Slider (50015) |  |
| `SpinButton` | Spinner (50016) |  |
| `ProgressBar` | ProgressBar (50012) |  |
| `TextField` | Edit (50004) |  |
| `TextArea` | Edit (50004) |  |
| `ComboBox` | ComboBox (50003) |  |
| `List` | List (50008) |  |
| `ListItem` | ListItem (50007) |  |
| `Tree` | Tree (50023) |  |
| `TreeItem` | TreeItem (50024) |  |
| `Table` | Table (50036) |  |
| `Row` | DataItem (50029) |  |
| `Cell` | Custom (50025) | cell |
| `ColumnHeader` | HeaderItem (50035) |  |
| `Grid` | DataGrid (50028) |  |
| `TabList` | Tab (50018) |  |
| `Tab` | TabItem (50019) |  |
| `TabPanel` | Pane (50033) |  |
| `Menu` | Menu (50009) |  |
| `MenuBar` | MenuBar (50010) |  |
| `MenuItem` | MenuItem (50011) |  |
| `Toolbar` | ToolBar (50021) |  |
| `Separator` | Separator (50038) |  |
| `Image` | Image (50006) |  |
| `Dialog` | Window (50032) |  |
| `Alert` | Text (50020) | alert |
| `Status` | Text (50020) | status |
| `ScrollArea` | Pane (50033) |  |
| `Splitter` | Pane (50033) | splitter |
| `Window` | Window (50032) |  |
| `Tooltip` | ToolTip (50022) |  |
| `Switch` | Button (50000) | toggle switch |
| `Heading` | Text (50020), with `HeadingLevel` (80051 for level 1 to 80059 for 9) |  |
| `Link` | Hyperlink (50005) |  |

AT-SPI (`atspiRole`, `atspiRoleName`; the numbers are `AtspiRole`):

| AccessRole | AT-SPI role (number) | role name |
|---|---|---|
| `Generic` | 39 | panel |
| `Group` | 39 | panel |
| `Text` | 29 | label |
| `Button` | 43 | push button |
| `Checkbox` | 7 | check box |
| `Radio` | 44 | radio button |
| `Slider` | 51 | slider |
| `SpinButton` | 52 | spin button |
| `ProgressBar` | 42 | progress bar |
| `TextField` | 79 | entry |
| `TextArea` | 61 | text |
| `ComboBox` | 11 | combo box |
| `List` | 31 | list |
| `ListItem` | 32 | list item |
| `Tree` | 65 | tree |
| `TreeItem` | 91 | tree item |
| `Table` | 55 | table |
| `Row` | 90 | table row |
| `Cell` | 56 | table cell |
| `ColumnHeader` | 10 | column header |
| `Grid` | 55 | table |
| `TabList` | 38 | page tab list |
| `Tab` | 37 | page tab |
| `TabPanel` | 39 | panel |
| `Menu` | 33 | menu |
| `MenuBar` | 34 | menu bar |
| `MenuItem` | 35 | menu item |
| `Toolbar` | 63 | tool bar |
| `Separator` | 50 | separator |
| `Image` | 27 | image |
| `Dialog` | 16 | dialog |
| `Alert` | 2 | alert |
| `Status` | 54 | status bar |
| `ScrollArea` | 49 | scroll pane |
| `Splitter` | 53 | split pane |
| `Window` | 23 | frame |
| `Tooltip` | 64 | tool tip |
| `Switch` | 62 | toggle button (not `ATSPI_ROLE_SWITCH`, 130, which only at-spi2-core 2.56 and later know) |
| `Heading` | 83 | heading, with its level in the attribute `level` |
| `Link` | 88 | link |

A `TextField` with `password` set is role 40, "password text", on AT-SPI.

NSAccessibility (`macRole`):

| AccessRole | NSAccessibility role | subrole |
|---|---|---|
| `Generic` | AXGroup |  |
| `Group` | AXGroup |  |
| `Text` | AXStaticText |  |
| `Button` | AXButton |  |
| `Checkbox` | AXCheckBox |  |
| `Radio` | AXRadioButton |  |
| `Slider` | AXSlider |  |
| `SpinButton` | AXIncrementor |  |
| `ProgressBar` | AXProgressIndicator |  |
| `TextField` | AXTextField | AXSecureTextField when `password` is set |
| `TextArea` | AXTextArea |  |
| `ComboBox` | AXPopUpButton |  |
| `List` | AXList |  |
| `ListItem` | AXStaticText, or AXGroup when the node has children | |
| `Tree` | AXOutline |  |
| `TreeItem` | AXRow | AXOutlineRow |
| `Table` | AXTable |  |
| `Row` | AXRow | AXTableRow |
| `Cell` | AXCell |  |
| `ColumnHeader` | AXButton | AXSortButton |
| `Grid` | AXList |  |
| `TabList` | AXTabGroup |  |
| `Tab` | AXRadioButton | AXTabButton |
| `TabPanel` | AXGroup |  |
| `Menu` | AXMenu |  |
| `MenuBar` | AXMenuBar |  |
| `MenuItem` | AXMenuItem |  |
| `Toolbar` | AXToolbar |  |
| `Separator` | AXSplitter |  |
| `Image` | AXImage |  |
| `Dialog` | AXGroup | AXDialog |
| `Alert` | AXGroup | AXApplicationAlert |
| `Status` | AXStaticText | AXApplicationStatus |
| `ScrollArea` | AXScrollArea |  |
| `Splitter` | AXSplitter |  |
| `Window` | AXGroup |  |
| `Tooltip` | AXHelpTag | |
| `Switch` | AXCheckBox | AXSwitch |
| `Heading` | AXHeading, whose value is the level (and not `info.value`) | |
| `Link` | AXLink | |


**What is not mapped.**

- UIA `ShowMenu` and `Dismiss` are not mapped: UIA has no pattern for them, and a reader reaches them through the keyboard. AT-SPI (`showmenu`, `dismiss`) and macOS (`accessibilityPerformShowMenu`, `accessibilityPerformCancel`) do map them.
- UIA `Refresh` is not mapped either: UIA has no pattern or custom action for it. AT-SPI maps it to the action `refresh`, and macOS to a custom action named "Refresh" (`accessibilityCustomActions`, VoiceOver's actions menu).
- UIA `Edit` is not mapped, for the same reason: a client there sets the text through the Value pattern (`SetText`). AT-SPI maps it to the action `edit`, and macOS to a custom action named "Edit".
- UIA's Value pattern on a widget with a range only tells the text of its value. Setting the text through it is refused, unless the widget offers `SetText`, as a `NumberField` does.
- UIA `RangeValue` and AT-SPI `CurrentValue` move one `step` at a time: there is no set-value action, so setting a value runs one `Increment` or `Decrement` towards it, not a jump to it.
- There are no per-character rectangles.
- AT-SPI screen coordinates equal window coordinates (the window's pixels): the window's screen origin needs X11 calls, and Wayland offers none.
- `Copy`, `Cut` and `Paste` in AT-SPI's `EditableText` are not performed (`CopyText` answers an empty reply; `CutText` and `PasteText` answer false). `SetTextContents`, `InsertText` and `DeleteText` work, except that a password field refuses the last two. An editable row or cell has no `Text` interface; there the last two edit the text it shows, its name. A row or cell whose `editText` differs from what it shows has no `EditableText` (section 4).
- Word boundaries are byte-class runs, not Unicode word segmentation: a byte of 0x80 or above (any non-ASCII text) counts as a word byte, and a newline counts as a trailing space, so a word unit can end past a line end.

The shared text rules (units, boundaries, UTF-8 and UTF-16 offsets) are `src/native/access_text.hpp`.

**Testing guard.** No test may reach the developer's real session or accessibility bus, where a screen reader may be running. Every Linux ctest test runs with `DBUS_SESSION_BUS_ADDRESS` and `AT_SPI_BUS_ADDRESS` unset (`cmake/WidgetBoxTestEnv.cmake`, applied to each test, the example smokes and the lavapipe job), and `test_main.cpp` unsets them again for a direct run. The AT-SPI test, `widgetbox_native_dbus`, is the one exception: it runs inside its own `dbus-run-session` with `tests/native/dbus-test-session.conf`, a private bus with no service directory, so it auto-starts no service (not `at-spi-bus-launcher`, which would read the user's settings). Without `dbus-run-session` the test is not registered locally; on CI (`CI` set, Linux) its absence is a configure error, so a missing `dbus` package fails the job. The Linux CI jobs install `dbus` for it.

### Other platforms

Every other platform (an unknown OS) returns null from `native::Platform::accessibility()`: no bridge, no tree, no cost. Linux always has the bridge: where `libdbus-1.so.3` does not load, or neither a session bus nor `AT_SPI_BUS_ADDRESS` is set, it starts no thread and never reports a reader, so it builds no tree and costs nothing either.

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

The bridge lives as long as the `Platform`: clear it from the Context first, as with `setHaptics(nullptr)`. A host that never calls `poll()` never learns that a screen reader is on, so it never builds a tree. A host with SDL windows attaches them through `sdl3::NativeLink` instead (`link.attach(mainWindow)`) and calls `link.poll()` in place of `native.poll()`, which it includes ([embedding guide](embedding-sdl3.md), section 11).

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

## 12. Known limits

- **iOS: collapsed containers' names are not spoken.** A named group's label is lost, and a dialog's name where it differs from its title (`setAccessibleName`), because containers are not elements (their children are; a dialog's title is one, a heading). Their actions are reachable (custom actions, prefixed by the container's name).
- **iOS: duplicate "Menu" custom actions.** When an element and an unnamed collapsed ancestor both offer `ShowMenu`, the rotor's Actions list "Menu" twice, with nothing to tell them apart (the element's comes first). Name the container (`setAccessibleName`) to get "<name>: Menu".
- **iOS: VoiceOver focus does not follow keyboard focus.** A widget focused by the app is not where VoiceOver's cursor goes.
- **iOS: no character navigation in text fields.** The elements do not implement `UITextInput`: VoiceOver reads the text and can activate the field, but cannot move by character or word inside it.
- **Android API 26 to 29: the values of non-text nodes are silent.** A `ComboBox`'s choice, for example, is not spoken unless `RangeInfo` covers it (`stateDescription` arrived in API 30).
- **Table part ids shift when columns are shown or hidden.** A table row takes `1 + visible columns` parts, so a column's visibility change renumbers every part; a screen reader's cursor on a cell then moves.
- **Grid positions follow the current column count.** A `GridView` reports `rows = ceil(items / columns)` and each item's row and column from `columns()`, which changes with the view's width. On Android a collection with one count unknown reports 1 for that dimension, and a tree is not flagged hierarchical.
- **Delegate widgets inside views.** A row's or a cell's delegate widgets (a `Checkbox` in a cell) are nodes only while their row is bound (on screen, overscan included); a row described on demand has no children. Their rects are clipped to the view like the rows'.
- **iOS: no collection info.** VoiceOver is not told a list's or table's row and column counts, nor a row's or cell's position (`rowCount`, `columnCount`, `rowIndex` and `columnIndex` reach Android and Windows, through UIA's Grid and GridItem patterns; a tree item's `level` reaches no platform): it does not say "row 3 of 40".
- **No "show on screen" action for a row.** A row a reader swipes to that is out of view stays out of view until the view is scrolled (Android's `ACTION_SHOW_ON_SCREEN` is not offered).
- **A world-screen projection must not throw.** Its exception is caught, the node gets an empty rect, and the error is deferred to the next `update()`.
- **Actions are queued until the next update.** `requestAccessibilityAction` returns whether the node exists and lists the action, not whether the action did anything: the action runs in the next `update()`. Android's `performAction` returns that early answer. An action on a row, a cell, a tab or another numbered part is dropped when its widget's parts changed between the snapshot the reader saw and the host's `poll()`. On macOS and iOS an element stands for the row, tab or day it had when VoiceOver last read it, so its action reaches that one through any later change, and is refused only once it is gone or no longer takes the action.

Desktop:

- **Windows: two attaches of one HWND leak the first reference.** Each `attach` subclasses the window, so attaching the same HWND twice leaves the first subclass's reference held. `WM_NCDESTROY` also assumes it arrives on the host thread (not asserted).
- **Any AX client's first query turns the reader on (macOS, Windows and Linux).** On macOS it stays on until the VoiceOver flag goes from true to false; on Windows until `refresh()` finds the flag false with no UIA client listening; on Linux until `ScreenReaderEnabled` goes from true to false. So the tree is kept for a client that is not a screen reader.
- **Linux and macOS: no collection info.** AT-SPI and NSAccessibility are not told a list's size, a table's or grid's row and column counts, a row's or cell's position, or a tree item's level (`rowCount`, `columnCount`, `rowIndex`, `columnIndex`, `level`): Orca and VoiceOver do not say "row 3 of 40" or "level 2".
- **Windows: NodeChanged with a new value also raises TextChanged,** because typing arrives as one `NodeChanged` carrying the value and the selection. The first value change of a node seen for the first time is silent on Windows and macOS (nothing is known to compare against).
- **Narrator may read a newline.** A word unit can end past a line end (the newline counts as a trailing space), so a word move crosses lines, as Ctrl+Right does in most editors.
- **macOS: a changed role or heading level posts no notification.** A client reads the new one the next time it asks. Windows raises `ControlType` and `HeadingLevel`, and AT-SPI sends `accessible-role` and the attribute `level`.
- **macOS: untested against a real VoiceOver.** The code compiles and its in-process AppKit test runs on CI only. Two points need the manual checklist: VoiceOver can speak twice while typing, and it may fall back to `accessibilityAttributedStringForRange:` and the selected-text-ranges attributes. `SelectedTextChanged` has no test seam.
- **AT-SPI: shutdown can wait.** The bridge thread's blocking calls to the buses (each connection's `Hello`, `AddMatch`, `GetAll`, `GetAddress`, `Embed`) are bounded at 5 s each, and shutdown is checked between them, so destroying the `Platform` can take up to 5 s if it lands inside one; and it waits indefinitely on a peer that stops reading during the flush of its outgoing queue.
- **AT-SPI text tracking copies the text.** While a reader is on the bus the bridge keeps a copy of each text node's text (a `TextEdit`'s whole document included) to report `TextChanged` spans, and each edit of such a node costs an O(n) comparison and copy. A node's first edit can be silent if its tree was published before the bridge went on the bus.
- **AT-SPI: `ChildrenChanged` names a guessed child** (the node's last child, or the node itself), because the snapshot event does not say which child was added.
- **AT-SPI: screen coordinates are window coordinates** (section 9).

## 13. Manual checklists (per release)

The automated tests cannot run a real screen reader, and nothing on Linux compiles the macOS code or runs a Windows reader. Run these by hand before a release, on the example app with the sample dialog (a `Dialog` with a text field, a checkbox, a slider, a button, a list and a toast).

**The common script.** Each reader goes through every item:

1. Navigate the dialog: the reader announces its name and each control's role, name and value in order.
2. Activate a button: it clicks once.
3. Toggle a checkbox: the new state is spoken, once.
4. Adjust a slider with the reader's increment and decrement: the new value is spoken, and each step moves it by one `step`.
5. Read a text field by character and by word with the caret keys, then type and delete: the reader says the character or word at the caret, and what was typed or deleted.
6. Walk a list's rows: each row's name, position and selected state.
7. Show a toast: it is spoken once, not repeated.
8. Close the dialog while focus is inside it: focus moves somewhere sensible and the reader does not go silent or stay on a node that is gone.

**Narrator (Windows).**

- The common script.
- First value change on first sighting: type into a field the reader has never seen; the first change is silent (known), later ones are spoken.
- Two attaches of one HWND: attach the same window twice (a test host) and confirm the tree still answers; note the leak.
- Words that cross a newline: in a multi-line field, move by word over a line end; Narrator may read the newline with the word, and that is expected.
- Run an embedded host that adds its own subclass (or a `SetWindowLongPtr` window procedure) after `attach`: the tree must appear, which needs that layer to pass `WM_GETOBJECT` on with `DefSubclassProc` (or `CallWindowProc`).

**NVDA (Windows).**

- The common script.
- In the text field, the arrow keys report characters and words (Ctrl+arrows), and a selection is read.
- Open a dialog with a title and a message: the title is said once, then the message.
- A toast and an `announce` call are spoken once.

**VoiceOver (macOS).**

- The common script, with VO keys.
- Possible double speech while typing: type a word into a text field and listen for every character being spoken twice (once as a value change, once as a text change). Record it; the remedy is `AXTextStateChangeType` in the notification's `userInfo`.
- The fallback attributes: with a text field focused, VO+Shift+Down into it and move by word and line; check that selection and the caret's line are read, and that VoiceOver is not falling back to `accessibilityAttributedStringForRange:` or `accessibilitySelectedTextRanges` for a field that should answer them directly.
- First value change on first sighting: as for Narrator.
- The VoiceOver flag: with VoiceOver on, `NSWorkspace.voiceOverEnabled` turns the reader on at launch; turn VoiceOver off while the app runs and the reader goes off.
- Another AX client (Accessibility Inspector) activates the reader and keeps it on after it quits (known).

**Orca (Linux).**

- Run in a session with the screen reader on (`gsettings set org.gnome.desktop.a11y.applications screen-reader-enabled true`), in the real session, never in the test.
- The common script. Orca's flat review shows each node's role from the AT-SPI table above.
- Text: Orca's caret navigation by character and word reports the right text, and a selection is announced.
- Quit the app while Orca is running: Orca recovers and the shutdown is prompt (it can take up to 5 s if the quit lands during a blocking bus call).

See also: [phones guide](mobile.md), [testing guide](testing.md), [languages guide](languages.md), [gestures guide](gestures.md), [theming guide](theming.md) and [packaging guide](packaging.md).
