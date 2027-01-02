# Theming WidgetBox

This guide covers how a widget gets its look: tokens, rules, parts and states, the `.wbtheme` file format, skins and images, hot reload and the lifetime rules of a loaded theme file. The headers are the reference: `widgetbox/theme.hpp` (`Theme`, `Style`, `StylePatch`, `Selector`, `themes::`), `widgetbox/theme_file.hpp` (`parseTheme`, `ThemeFile`), `widgetbox/image.hpp` (`decodeImage`, `ImageAsset`) and `widgetbox/app.hpp` (`App::loadTheme`, `App::unloadTheme`). The working example is `examples/theme_switcher/`, whose `themes/*.wbtheme` files spell out every built-in rule.

All lengths in a theme (radii, padding, borders, font sizes, shadows) are layout units, which the UI scale and the display scale multiply into pixels. Times are seconds.

## 1. Tokens and the built-in themes

A `Theme` is a set of **tokens** plus an ordered list of **rules**. `ThemeTokens` holds the design values:

| Group | Tokens |
|---|---|
| Palette (colours) | `background`, `surface`, `surface-raised`, `primary`, `on-primary`, `text`, `text-muted`, `border`, `focus-ring`, `danger`, `success`, `warning`, `scrim` (the dimming layer behind a modal dialog) |
| Numbers | `radius-sm`, `radius-md`, `radius-lg`, `spacing-unit`, `border-width`, `font-size`, `transition` (seconds) |
| Density (numbers) | `control-pad-x`, `control-pad-y` (Button, Dropdown, TextField vertical; `control-pad-y` alone pads a ToolButton on every side), `item-pad-x`, `item-pad-y` (TextField horizontal, DropdownItem, Tooltip, MenuItem, MenuBarItem), `panel-pad` (Panel, the Dialog card, Toast). Defaults 12, 6, 8, 5, 12 |
| String | `font-family` |
| Shadows | `elevation-1`, `elevation-2` |
| Flag | `light` (`ThemeTokens::isLight`: whether hover and press tint toward black in the built-in rules) |

`spacing-unit` is a host token: the built-in rules no longer read it (the pad tokens replaced it), so a host may use it for its own layout.

`wb::themes::dark()` and `wb::themes::light()` are the two built-in themes: each is `themes::fromTokens` over `themes::darkTokens()` or `themes::lightTokens()`, which generates a rule for every widget from the tokens. Both return one shared, read-only instance.

`themes::editorDark()` and `themes::editorLight()` (over `editorDarkTokens()` and `editorLightTokens()`) are the same themes at editor density: `font-size` 12, `spacing-unit` 3, radii 3, 4 and 6, `control-pad-x` 8, `control-pad-y` 3, `item-pad-x` 6, `item-pad-y` 2, `panel-pad` 6, `transition` 0.08. They share the palette, including `success`, `warning` and `scrim` (dark `#3FB950`, `#D29922`, `#00000080`; light `#1A7F37`, `#9A6700`, `#0000004D`). A token change through a theme swap or hot reload re-measures the affected widgets. To customise one in C++, copy it and add rules:

```cpp
auto t = std::make_shared<Theme>(*themes::dark());
t->rule({"Button"}, {.radius = 8});
```

Or edit the tokens and generate a fresh theme with `themes::fromTokens(tokens)`. Set a theme with `Context::setTheme`. Widgets re-resolve their styles on the next `Context::update()` after the theme or its content changes (`Theme::generation`).

`Theme::setTokens` replaces only the tokens: rules already added keep the values they were built with. A theme **file** avoids that trap, because `@base` regenerates the built-in rules from the final tokens (section 6).

## 2. Rules: selectors, tags, states, specificity and parts

A rule is a `Selector` plus a `StylePatch`. `Theme::resolve(type, tag, state, part)` starts from the token defaults (foreground `text`, border `border`, the font size and family, a focus ring of `focus-ring`, 2 wide), then applies every matching rule in ascending specificity, and rules of equal specificity in insertion order (file order in a theme file).

A selector has up to four pieces:

- **Type**: `Button`, `Checkbox`, ... the widget's `typeName()`. `*` or an omitted type matches any widget. Only the exact name matches, never a base class's: a subclass that overrides `typeName()` (a `Panel` subclass returning `"PauseScreen"`, say) gets the `PauseScreen` rules and no `Panel` or `Panel.<tag>` rules. Keep the base's `typeName()` when the subclass should be styled as one (the game UI example's menu screens stay `Panel` for this).
- **Tag**: `.danger`, set with `Widget::setTag`. `Button.danger` needs both.
- **Part**: `::indicator`, a named piece of the widget (the table below). A part rule styles only that part, and a widget rule never styles a part.
- **States**: `:hover`, `:pressed`, `:focus`, `:disabled`, `:checked` (a checked `Checkbox`, `Radio`, `Switch` or checkable `Button`, a selected row or cell, the current tab, a Calendar's selected day), `:readonly` (a read-only `TextField` or `TextEdit`), `:invalid` (any widget with an invalid reason: a `TextField` holding text it cannot accept, a `DateField` and its text field, a `PropertyGrid` editor showing a refused edit, or a widget the app marks; see below). All listed states must be set on the widget, or lent to it by its parent (`setInheritedStates`, below).

`:readonly` is set while a `TextField` or a `TextEdit` is read-only (`setReadOnly(true)`), and so also on a `NumberField` or `ComboBox` made read-only through TextField's setter. The built-in themes fill a read-only TextField, NumberField or ComboBox with `$surface` and give TextEdit no read-only look, so existing read-only logs look the same. A theme file can mark it more strongly:

```
TextField:readonly { background: $surface; border-color: $surface }
TextEdit:readonly { background: $surface }
```

`:invalid` (`WidgetState::Invalid`) is set on any widget while it has an invalid reason (`Widget::setInvalidReason`, which also makes the reason its accessibility description): a `DateField` and its text field while the typed date does not parse or lies outside the range, a `PropertyGrid` editor showing a refused edit, or any widget the app marks. The built-in themes have `:invalid` rules (a `$danger` border) for `TextField`, `NumberField`, `ComboBox`, `Button`, the `Checkbox` and `Radio` indicators, `Dropdown`, `ColorButton` and `TextEdit`; other widgets take the state without a built-in look. The text fields' rule comes after the hover and focus rules, so it shows through both:

```
TextField:invalid { border-color: $danger }
```

`WidgetState::ReadOnly` is set only by the widgets themselves (a protected `Widget::setReadOnlyState`, for a custom widget that can be read-only).

Specificity is 1 for a type, 10 for a tag and 100 per state. A part adds nothing. So `Button:hover` (101) beats `Button.primary` (11), which beats `Button` (1).

**One widget from code.** `Widget::setStylePatch(part, states, patch)` puts a `StylePatch` on that widget alone, with no tag and no rule: `label.setStylePatch(wb::StylePatch{.foreground = rarityColor})` colours one label, `bar.setStylePatch("fill", {}, wb::StylePatch{.background = c})` one bar's fill. The entries apply after every theme rule and after the code skins (the [skinning guide](skinning.md), section 7), matched and ordered like code skins: an entry matches when `state().hasAll(states)`, and entries naming more states apply later. `std::nullopt` removes an entry, `clearStylePatches()` removes them all. A change re-resolves at once without a transition, and relayouts only when the patch sets `padding`, `borderWidth`, `fontSize` or `fontFamily`. Theme rules stay the better fit for looks that should follow a theme switch or a hot reload.

The widgets and their parts. Every part that draws a box or a shape can be drawn from an image: a box takes `skin` (with `skin-tint`, `skin-fit` and `image-rendering`) in place of its background, and a shape-drawn glyph (a tick, a dot, a dash, an arrow, a chevron, a grip, a close cross) takes `mark` (with `mark-tint`) in place of its colour; the [skinning guide](skinning.md), section 2, lists which is which. Text parts take no image.

| Widget (`typeName`) | Parts | States used by the built-in rules |
|---|---|---|
| `Panel` (tag `frame`: a border, no fill) | none | |
| `Label` (tag `file-error`: a file dialog's status line, a listing error or a folder that could not be made; `$danger` in the built-in rules. Tag `property-error`: a property grid row's "Error: ..." (a getter, `children()` or an array that threw, or an editor factory that failed); `$danger`. Tag `property-note`: a property grid's notes, an array's "N elements", "Arrays differ in size", "No editor for '<key>'" and the depth limit's ellipsis; `$text-muted`. Tag `find-error`: a TextEdit find bar's status while the pattern is invalid (its error message); `$danger`. Tag `dialog-error`: an input dialog's error line under its field (`askText`, `askNumber`: why OK is disabled); `$danger`. Tag `tooltip-text`: a rich tooltip's text (`Widget::setTooltip(RichText)`); `$text`, `font-size: 12`) | none | |
| `DragLabel` (a Label that scrubs a `NumberField`; transparent like Label) | none | pressed (the primary colour while it is dragged) |
| `Button` | none | hover, pressed, disabled, checked (a checkable button that is on: `setCheckable`) |
| `Checkbox` | `indicator`, `mixed` (drawn instead of the indicator while the box is indeterminate: its background fills the box, its foreground draws the 8 x 2 dash) | disabled; on `indicator`: hover, checked, pressed, disabled; on `mixed`: disabled |
| `Radio` | `indicator` | disabled; on the part: hover, checked, pressed, disabled |
| `Switch` | `track`, `thumb` (the thumb slides over the `thumb` part's `transition` when the switch flips) | disabled; on `track`: hover, checked, pressed, disabled; on `thumb`: disabled |
| `Calendar` (a month grid; the built-in rules give it no ring of its own, the selected day draws its part's `focus-ring` while the calendar has focus, or the first selectable day when the page shows another month) | `header` (the month and year, between the buttons), `weekday` (each weekday name), `day` (a day of the visible month), `today` (today's date, wherever it falls), `outside` (a day of the month before or after) | `day`, `today` and `outside`: hover, pressed, checked (the selected day), disabled (outside the range, or the calendar disabled); `header`: disabled |
| `CalendarButton` (a Calendar's previous and next month buttons, flat in the built-in rules) | none | hover, pressed, disabled (no month to turn to) |
| `DateField` (a row of a `TextField` and a `DateFieldButton`, transparent in the built-in rules; its text field takes the `TextField` rules) | none | invalid (the typed date does not parse or is out of range) |
| `DateFieldButton` (a DateField's calendar button, flat in the built-in rules) | none | hover, pressed, disabled |
| `TimeField` (a TextField's box in the built-in rules) | `segment` (each of the hours, minutes, seconds and AM/PM), `placeholder` (the dashes of an empty field: its `color`) | hover, focus, disabled, `:invalid` (a time outside its range); on `segment`: focus (the current segment while the field has focus: the selection colour), disabled |
| `Slider` | `track`, `fill`, `thumb` | `fill` and `thumb`: disabled |
| `ProgressBar` | `fill` | |
| `TextField` (the tag `item-editor`, `TextField.item-editor`, is the field a list, tree or grid edits a row in and a table a cell, `ItemView::setEditable`: little padding in the built-in rules, so it fits the row) | `selection`, `placeholder` | hover, focus, disabled, readonly (the built-in themes fill it with the surface colour), invalid (the built-in themes draw the border in the danger colour) |
| `NumberField` (its own type, so it repeats TextField's seven rules: a `TextField` rule does not reach it) | `selection`, `placeholder` (the dash of a mixed field), `prefix` (the label drawn inside the field at its start, such as "X": its foreground, and its right padding as the gap to the value), `suffix` (the same at its end, such as "px": its left padding is the gap), `fill` (the value's fraction under the text when the range is finite: its background) | hover, focus, disabled, readonly |
| `ComboBox` (its own type, repeating TextField's seven rules) | `selection`, `placeholder`, `arrow` (the chevron in the room kept at the field's end: its foreground) | hover, focus, disabled, readonly |
| `ComboList` (a ComboBox's open list, a ListView on the popup's card; transparent in the built-in rules, its rows are `ListRow`s, never tagged `inactive`) | as `ListView` | |
| `TextEdit` (the multi-line editor, a ScrollArea of its own type: TextField's look, its padding around the text inside the scrolled content; a `ScrollArea` rule does not reach it) | `thumb`, `track` and `refresh` (as ScrollArea's), `selection` (behind selected text, and one space advance past a line whose line break is selected: its background), `placeholder` (the text shown while the document is empty: its foreground), `current-line` (across the row of each caret with an empty selection while the editor has focus: its background), `find-match` (behind every find match in view: its background), `find-current` (behind the current match, instead of `find-match`: its background). Painted in that order under the glyphs: current line, Highlight decorations, span backgrounds, find matches, selection (then the glyphs and the other decoration kinds; the [TextEdit guide](text-edit.md), section 10). The gutter's parts: `gutter` (the strip where the rows start, left of the text or right of it in a right-to-left layout: its background, and its left and right padding around the line numbers), `line-number` (each line's number: its foreground), `line-number-current` (the number of a line holding a caret, instead of `line-number`: its foreground), `fold-marker` (the folding column's arrows: its foreground), `fold` (the box after a folded line, showing an ellipsis: its background, radius, horizontal padding and foreground). `direction-mark` (the box of a direction mark that `setDirectionMarksShown` shows, drawn over the selection: its background, border, radius, and the foreground of the code in it; its size comes from the font, so its padding is not used, and a background that lets the selection through suits it) | hover, focus, disabled, readonly (no built-in look); `thumb`: hover |
| `TextFindBar` (a TextEdit's find and replace bar, over the viewport's top-right corner, or top-left in a right-to-left layout: background, border, radius, padding, shadow; its fields are `TextField`s, its Previous, Next, close, Replace and Replace All are `Button`s, its status a `Label`) | none | |
| `FindToggle` (the bar's "Aa", "W" and ".*" option toggles, buttons of their own type: a `Button` rule does not reach them) | none | hover, checked (the option is on) |
| `SelectionHandle` (the touch selection handles: overlay widgets shown at the ends of a touch selection and under a caret. A teardrop knob with its stem, or a lollipop stem and knob, by `GestureSettings::selectionHandles`) | none | |
| `EditBar` (the touch edit bar of Cut, Copy, Paste, Select All and More, on its own card in the overlay: `background`, `border`, `border-width`, `radius`, `padding`, `shadow`) | `item` (each action: `foreground`, `padding`, `radius`, `background` and the transition; its label is drawn in the widget's font), `separator` (the 1-unit line between items: `background`) | `item`: hover, pressed |
| `Dropdown` | `arrow`, `placeholder` | hover, pressed, disabled |
| `DropdownItem` (the rows of the open list) | none | hover, focus, checked, disabled |
| `ScrollArea` | `thumb`, `track` (under the thumb, drawn only while its bar shows; transparent in the built-in rules). Both are drawn over the content, or in the room a scrollbar gutter keeps beside it (`setScrollbarGutter`, [layout guide](layout.md)). `refresh`: the pull-to-refresh indicator (`setPullToRefresh`, [layout guide](layout.md)), a 32-unit square centred in the room the pull opens above the content: its background (or skin) and radius are the disc, its foreground the spinner arc, `border-width` the arc's width (2.5 when 0); built-in: `$surface-raised`, `$primary`, radius 16. The subclasses below list it too | `thumb`: hover. Its focus ring (`focus-ring: 2 -2 $focus-ring` in the built-in rules) is inset and shows while a keyboard-scrollable area has focus (section 4) |
| `ListView`, `TreeView`, `TableBody` (the view; `TableBody` is a table's rows, under its `TableHeader`; the built-in rules give it no ring, `focus-ring: none`: its current row draws one) | `thumb` and `track` (the scrollbars, as ScrollArea's; `track` is transparent in the built-in rules), `refresh` (as ScrollArea's), `dropIndicator` (where a drag would drop: between rows a line `border-width` thick in its background, on an item the item's outline in its border colour; built-in: `$primary`, 2) | |
| `ListRow`, `TreeRow`, `TableRow` (the rows of a list, a tree and a table; tag `inactive` while focus is outside the view. A table row draws each cell's text and icon in the row's foreground and font) | `TreeRow` only: `branch` (the expander arrow, drawn in the part's foreground) | hover, checked (a selected row); `.inactive:checked` (the selection of an unfocused view); `branch`: hover; disabled (a disabled row, or a disabled view). The current row draws the row's `focus-ring` while the view has focus |
| `TableHeader` (a table's sticky header; its own style fills it and draws a bottom line `border-width` thick in its border colour. A `TableView` itself draws nothing) | `section` (each column: its background, a separator at its end (the right side, or the left one in a right-to-left layout) `border-width` wide in its border colour and the title, elided and aligned like the column, in its foreground and font inside its padding; that font also sets the header's height), `sortArrow` (the sorted column's chevron, in its foreground) | `section`: hover (the section under the pointer), pressed (the pressed or dragged section), checked (the sorted column) |
| `GridView` (a thumbnail grid; its padding is the margin around the cells; no ring, its current cell draws one) | `thumb`, `track` and `refresh` (as ScrollArea's), `marquee` (the rubber band: its background, and its border colour `border-width` wide), `dropIndicator` (as for the views above: a line between cells, a cell's outline on it) | |
| `GridCell` (a grid's cells: the icon fitted in the top square, the text centred below, inside its padding; tag `inactive` while focus is outside the grid) | none | hover, checked (a selected cell); `.inactive:checked`; disabled. The current cell draws the cell's `focus-ring` while the grid has focus |
| `DragPreview` (the card that follows the pointer during a drag, in the overlay; tag `refused` while nothing accepts the drag, muted in the built-in rules; tag `window` when it fills a preview OS window outside every window (a dock tear-off's window-sized ghost), where `refused` never replaces it: give `DragPreview.window` an opaque background, since the window clears to the theme background around it, and the built-in rules use `surface` with a 2-unit `primary` border) | none | |
| `Separator` | none | |
| `Tooltip`, `Popup` (a rich tooltip's text is a Label child styled by `Label.tooltip-text`) | none | |
| `Menu` (a popup: the raised box around the items) | none | |
| `MenuItem` (a command, action or submenu row of a Menu) | `check` (the tick or radio dot), `shortcut` (the shortcut text, at the end side), `arrow` (the submenu arrow) | hover, focus, disabled. The mnemonic underline uses the item's foreground |
| `MenuBar` | none | |
| `MenuBarItem` (a title of the bar) | none | hover, focus, checked (its menu is open) |
| `Toolbar` | none | |
| `ToolButton` | none | hover, pressed, checked (a checked checkable command), disabled |
| `ToolbarOverflow` (the chevron at the end of a toolbar whose tool buttons do not all fit; drawn in its foreground, its padding around it) | none | hover, pressed, disabled |
| `Splitter` (tag `dock`: the splitters a `DockSpace` builds between its stacks, so `Splitter.dock::handle` styles only those; the built-in rules style both alike) | `handle` (between two panes: its background, then a centred line `border-width` wide in its border colour) | on the part: hover (the hovered handle), pressed (the dragged one), focus (`Splitter::handle:focus`: the current handle of a focused splitter, keyboard resizing) |
| `TabBar` (its own style fills it and draws a bottom line `border-width` thick in its border colour, as `TableHeader`; tag `active` on the bar of a DockSpace's active stack) | `tab` (each tab: background, foreground, padding, radius, font; the current tab of a focused bar draws its `focus-ring`), `close` (a closable tab's close button), `indicator` (the 2-unit bar under the current tab, its background; `TabBar.active::indicator` for the active dock stack), `overflow` (the chevron at the end when the tabs do not fit, its foreground), `insert` (the 2-unit insertion caret of a reorder or a dock drag, its background) | `tab`: hover, pressed, checked (the current tab), disabled; `close`: hover, disabled |
| `TabView` (behind its pages, under its bar) | none | |
| `DockArea`, `DockSpace` (a dock area's background; `DockSpace` is the main area's type, so it needs its own rule) | none | |
| `DockStack` (a dock tab stack: a `TabView` of panels, bordered) | `empty` (the "Drop panels here" text of an empty main area, its foreground) | |
| `DockPanel` (a panel's box over its stack; transparent in the built-in rules) | none | |
| `DockFrame` (a floating frame in the window's overlay: background, border, radius and shadow; its area fills it inside the border) | none | |
| `DockDropOverlay` (a dock drag's feedback over the window; never hit) | `preview` (where the panels would land: background, border, radius), `marker` (the explicit drop targets: a card with its border, radius and shadow, the arrow or square in its foreground), `markerHot` (the marker in use) | |
| `Dialog` (its own background is the scrim over the window; `$scrim` in the built-in rules) | `card`, `title`, `grip` (a resizable card's grip at the bottom right, or at the bottom left in a right-to-left layout: three diagonal lines in its foreground) | |
| `ColorPicker` (a composite of the widgets below and NumberFields, DragLabels, a TextField and a Dropdown) | `preview` (the old and new colour swatches: border, radius), `checker` (the squares under translucent colours: background and foreground are the light and dark squares) | |
| `ColorArea` (the picker's saturation-value area; focusable, with a focus ring) | `marker` (the ring at the chosen point: border, radius, shadow) | |
| `ColorStrip` (the picker's strips; tags `hue` and `alpha`; focusable, with a focus ring) | `thumb` (the handle), `checker` (as ColorPicker's, under the alpha ramp) | |
| `ColorButton` (a swatch button that opens a ColorPicker in a popup) | `swatch` (the colour: border, radius), `checker` (as ColorPicker's, under a translucent colour) | hover, pressed, disabled |
| `PropertyGrid` (the inspector: a search `TextField` above a `ScrollArea` of headers and rows; transparent in the built-in rules) | none | |
| `PropertyCategory` (a property grid's collapsible category header: its background strip, the name in its foreground; focusable, with a focus ring) | `arrow` (the expand chevron, in its foreground) | hover |
| `PropertyRow` (one property: the name column, then the editor; tag `drop` while a drag its field accepts is over it, a tag the host gave the row returning afterwards; its padding insets the name and the editor; an Object or Array row is focusable and draws its focus ring) | `arrow` (an Object or Array row's chevron, in its foreground), `grip` (the dots before a movable array element's name, in its foreground), `insert` (the 2-unit insertion line of an element drag, above or below the row, in its background) | |
| `Toast` (tags `info`, `success`, `warning`, `error`) | `accent`, `close` | `close`: hover (the toast's own hover: the x lights while the pointer is anywhere over the toast except its action button, not only over the x) |
| `ValueBar` (a HUD value bar, [animation](animation.md) section 10: its own background and radius are the track) | `fill` (the current value), `lag` (what a hit took, trailing the fill), `gain` (what a heal gave, ahead of the fill), each its background and radius; built-in: `$primary`, `$warning`, `$success`, radius 3, over a `$border` track | |
| `Counter` (a counting number, with decimals or a time format; drawn in its foreground and font, with its text decorations; transparent, with no built-in rule) | none | |
| `Image` (draws its texture with its `image-rendering`) | none | |
| `Spacer`, `Row`, `Column`, `Grid`, `Canvas` | none | |

**Virtual types: TextEdit's classes.** Three types name no widget. A TextEdit resolves them with the class a host gave its data as the tag, so a theme file restyles syntax colours and diagnostics with the rest of the UI (the [TextEdit guide](text-edit.md), sections 9 to 11):

| Virtual type | Classes with built-in rules | Style fields read |
|---|---|---|
| `TextSpan.<class>` (a styled range, `TextEdit::setLineSpans`) | the code module's eleven syntax classes, `keyword`, `type`, `builtin`, `constant`, `function`, `number`, `string`, `escape`, `comment`, `preprocessor` and `decorator` (a colour each, one set for dark themes and one for light; `$syntax-<class>` in the example files); a host may add its own classes as rules, or override one in code with `setSpanStyle` | `foreground` (the glyphs; ignored while the TextEdit is disabled), `background` (behind the span), `font-family`, `font-weight` and `font-style` (a missing face is synthesised). A field equal to the class-less `TextSpan`'s counts as unset, so the TextEdit's own applies |
| `TextDecoration.<class>` (`TextEdit::setDecorations`) | `error` (`$danger`), `warning` (`$warning`), `info` (`$primary`), `hint` (`$text-muted`), `highlight` (`alpha($primary, 20%)` background), `box` (a 1-unit `$text-muted` border with `$radius-sm`), `snippet` (the code module's snippet tab stops: a 1-unit `alpha($primary, 40%)` border with `$radius-sm`) | by the decoration's kind: Highlight `background`; Underline, Squiggle and Strike `foreground`; Box `border-color`, `border-width` (at least 1) and `radius`. A class without a rule gets the defaults: the text colour, the border colour, no background |
| `GutterMarker.<class>` (`TextEdit::setGutterMarker`) | `error` (`$danger`), `warning` (`$warning`), `info` (`$primary`), `breakpoint` (`$danger`) | `foreground` (a monochrome icon's tint, the marker's text, or the filled circle) |

Selectors with states or parts never match these: they are resolved with no state and no part.

**A child styled by its parent's state.** A rule matches the widget's own states, so an icon inside a checkable `Button` doesn't see the Button's `:checked`. `Widget::setInheritedStates(bits)` lends it some of its parent's states for styling: theme rules, skins and transitions match the child as if it also had `parent()->state() & bits`. Its `state()`, accessibility and focus ring stay its own. Only the direct parent's state counts, and a change of it restyles the child in the next update, with the child's own transition. A widget that doesn't use it costs nothing.

```cpp
auto& like = row.add<wb::Button>();
like.setCheckable(true);
auto& heart = like.add<Icon>("heart");  // an app widget, typeName() "Icon"
heart.setInheritedStates(wb::WidgetState::Checked | wb::WidgetState::Hovered);
```

```
Icon.heart { skin: image("icons/heart.svg"); skin-tint: $text-muted }
Icon.heart:checked { skin: image("icons/heart-on.svg"); skin-tint: $primary }
Icon.heart:hover { skin-tint: $text }
```

The `widgetbox_media_player` example's Like, Mute and page buttons style their icons this way.

**The code module's look** ([code module guide](code.md), section 9). The syntax colours are the `TextSpan` rules above; the example theme files define them as the custom tokens `syntax-keyword` ... `syntax-decorator` (every file that sets `hover-tint` sets them too) and `widgets.wbtheme` reads them, so a theme recolours code with one token each. `TextEdit.code` (the tag `CodeEditor` gives its TextEdit) and `Label.code-hover-code` (a code-only hover answer) get the family `"JetBrains Mono"`, which `widgetbox::code` embeds and registers; a rule of yours (after `@font` for another face) overrides it. `Label.active-parameter` (the signature hint's current argument: `$primary`, `font-weight: 600`) and `Label.code-signature-doc` (`$text-muted`) style the signature hint. The module's popups and labels carry tags a theme can target, with no built-in rules of their own: `Popup.code-completion` (the completion list) with `Label.code-completion-detail`, `Popup.code-hover` (the hover card) with `Label.code-hover-diagnostic`, and `Popup.code-signature`. A host adds its own classes as ordinary rules, in code (`theme->rule({"GutterMarker", "bookmark"}, {.foreground = ...})`, as the editor shell does) or in a file (`GutterMarker.bookmark { color: $primary }`).

For example, `Slider::thumb:disabled` styles the thumb of a disabled slider. Two tagged built-in children can be styled too: a Dialog's button row is a `Row` tagged `dialog-buttons`, and a toast's action is a `Button` tagged `toast-action`. `widgets.wbtheme` in the example spells out all the built-in rules.

The data view rows are pooled: a view rebinds the same row widget to other rows as it scrolls. So:

- The view owns a row's tag (`inactive`, or none): a tag set on a row by other code is overwritten at the next focus change.
- Rows have one height per view, derived from the row style's font and padding. An app can change that:
  - `setRowHeight` fixes the height,
  - `setRowHeights` gives each row its own,
  - `setRowSizing(RowSizing::Measured)` fits each row to its content.
- Rows take no `transition`: the built-in rules give them none, so a recycled row never fades from another row's look. Give `ListRow`, `TreeRow`, `TableRow` or `GridCell` a transition only if you accept that fade.

### Touch selection handles and the edit bar

`SelectionHandle`'s `background` is the knob and stem colour and its `radius` the knob radius (the hit area is at least 22 units around the knob, whatever the radius); `skin` and `mark` restyle it as for any widget. The bar reads its own fields, and each `item` its own foreground, padding and per-state background. The built-in rules (in this file's syntax, as in `examples/theme_switcher/themes/widgets.wbtheme`):

```
SelectionHandle { background: $primary; radius: 11 }
EditBar::item:hover { background: alpha($primary, 20%) }
```

A theme that rounds the bar into a pill overrides one rule: `EditBar { radius: 24; padding: 6 }`. The [gestures guide](gestures.md) section 9 and the [phones guide](mobile.md) section 14 say when each shows.

## 3. Relative mixes, and why state rules tint tagged widgets

A colour field can be **absolute** (`background: #2A2D35`) or a **relative mix**, `mix(color, percent)`: "this much of the way toward `color`" applied to whatever the style holds at that point. All relative mixes run after every absolute field of the resolved style. So this pair:

```wbtheme
Button { background: #102030 }
Button:hover { background: mix(white, 6%) }
```

gives a hovered button 6 % toward white of *its own* background, whatever type and tag rules made that background. That is why a `Button.primary` or `Button.danger` hovers and presses in its own colour: the state rule does not replace the tag's background, it tints it. Hovered and pressed together apply both, hover first.

In C++ the same values are `StylePatch::backgroundMix`, `foregroundMix` and `borderMix` (a `ColorMix{toward, amount}`).

The direction is the theme's choice. The built-in dark theme tints toward white, the light theme toward black. The example files carry that choice in custom tokens, `hover-tint`, `hover-amount`, `press-tint` and `press-amount`, and write `mix($hover-tint, $hover-amount)`.

Two other colour functions produce absolute colours:

- `mix(a, b, p%)`: `a` lerped toward `b` by `p / 100`. `mix(#000000, #FFFFFF, 50%)` is mid grey.
- `alpha(c, p%)`: `c` with its alpha **replaced** (not multiplied) by `p / 100`. `alpha($text-muted, 50%)` has alpha 0x80, `70%` gives 0xB3 and `20%` gives 0x33.

## 4. Focus ring, fonts and transitions

**Focus ring.** `Style::focusRing` is `{color, width, offset}`: the ring's inner edge sits `offset` outside the widget bounds (negative moves it inside) and it is stroked `width` wide. It defaults to `focus-ring`, 2 wide, offset 0. A transparent colour or a width of 0 or less draws no ring. In a file:

```wbtheme
A { shadow: 0 1 3 #00000059; focus-ring: 3 1 #FF0000 }
A.flat { shadow: none; focus-ring: none }
B { focus-ring: 2 -1.5 white }
```

A ring follows the widget's `radius`, so `Checkbox` and `Radio` (which have no fill or border) carry a `radius` only to round the ring.

`focus-ring-skin` (section 7) draws an image instead of the stroke, as a nine-slice over the bounds outset by the ring's offset plus width (so the image's centre should be transparent). It shows when the stroke would (a width above 0 is still needed, the colour may be transparent), is drawn untinted and ignores the ring's colour ([skinning guide](skinning.md), section 4).

A ScrollArea's ring is inset (a negative offset), so one that fills the window still shows it. It is drawn under the area's content, so opaque content covering the edges hides it. Give that content a margin, or the area a padding, if the ring must show.

**Fonts.** `font-family` selects a family by name, and `font-weight` (100 to 900, `normal` or `bold`) and `font-style` (`normal` or `italic`) pick a face within it (`Style::fontWeight` and `fontItalic`, passed to the `FontProvider` as a `FontKey`; `wb::text` picks the nearest face the family holds and synthesises a missing bold or italic). A family name such as `"Inter SemiBold"` still works. The family is passed to the `FontProvider`; the default is the theme's `font-family` token. A theme file can register more faces with `@font "Family Name" "path.ttf";`, loaded through `ThemeFileOptions::loadFont` (`App::loadTheme` fills it in when `wb::text` is installed). A font is registered once per (family, path) for a ThemeFile's life, and font files are not hot reloaded. Without a loader every `@font` gives the Warning "fonts need a loader: '<path>' is not loaded".

**Text spacing and decorations.** `line-height` multiplies the font's line height: every line's pitch, with the extra room split above and below the line. Only widgets whose text can run to several lines honour it: `Label` (a one-line Label grows too), `TextEdit` (and so the code editor), the tooltip, `Toast`, a `Checkbox`, `Radio` or `Switch` with `setWrap(true)`, and text a widget of your own draws ([custom drawing](custom-drawing.md)). Single-line widgets ignore it: `TextField`, `Button`, `Dropdown`, `TableHeader`, `TabBar`, item view rows, menus, `Dialog` titles and the HUD widgets. `letter-spacing` adds layout units after each cluster but the last on a line; caret positions in a TextField or a TextEdit follow it. A `Label` can also stop after a number of lines with an ellipsis (`Label::setMaxLines`). `text-outline: width colour` strokes the glyphs and `text-shadow: x y [blur] colour` draws them again, offset and blurred, under the outline and the fill. Both can be set together, and neither changes a measured size, so a widget that needs room for them adds padding. The outline grows outward from each glyph's edge, so the text on top keeps its weight; a shadow under an outline has the outline's shape. They are drawn by every widget that draws its text through its style: `Label`, `Button`, the toggles, `Dropdown`, menus, `TabBar`, `TableHeader`, item view rows, the tooltip, `Toast`, `Dialog` titles, the HUD widgets (`Counter`, `TransientLayer`, `Compass` labels), the other labels built on them, and a widget of your own that uses `Widget::drawText`. Editable text (`TextField`, `TextEdit` and the code editor) has no decorations. A transparent `foreground` hides only the fill, so an outline or a shadow alone gives hollow text; to fade text out, use the widget's opacity, which fades the fill and its decorations together. The outline and the blur need the built-in `FontSystem`: over another `FontProvider` the outline is not drawn and the shadow is the plain glyphs at its offset. With a `transition`, `letter-spacing` interpolates, as does `line-height` between two set values (to or from `normal`, the font's own, it snaps half-way, so lines never squeeze together on the way), an outline or a shadow set on both sides interpolates its colours and the shadow's offset while the outline width and the shadow blur snap half-way (each width or blur is rasterized glyphs of its own, so they never animate), and `font-weight`, `font-style` and a decoration set on one side only snap half-way.

**Rich text.** `Label::setRichText` shows text in several styles with inline prompts and images, from code (`RichText` items: `RichSpan`, `InlinePrompt`, `InlineImage`) or from markup with `RichText::parse`: `[b]`, `[i]`, `[u]`, `[color=#rrggbb]` (or `#rgb`, `#rrggbbaa`), `[size=N]` and `[font=name]`, each closed by its `[/tag]`, plus `[prompt=A]` or `[prompt=Ctrl+S]`, `[prompt=A|Enter]` (a pad button, and the key shown in place of it for keyboard and mouse, as `ButtonPrompt::setKey`; both halves must be valid) and `[img=name w h]`; `[[` is a literal `[`, and anything malformed shows as the text it is. Each span takes whatever it does not set from the label's style, so a theme still sets the font, size and colour; a span's colour replaces only the fill, and the style's `text-outline` and `text-shadow` apply to every span. Wrapping, `setMaxLines`, elide and `setTextAlign` work across spans. A prompt draws what a `ButtonPrompt` for the same button or key would show (the theme's prompt icon, the built-in glyph or a keycap), as tall as the text's ascent, and follows the input family; an image draws the texture its name resolves to through the context's texture resolver. The label's `text()`, and what a screen reader reads, is the plain text, with each prompt read as its name.

```wbtheme
Label.hud { font-weight: bold; letter-spacing: 0.5; text-outline: 1.5 #000000C0; text-shadow: 0 2 3 #00000080 }
Label.note { font-style: italic; line-height: 1.4 }
```

```cpp
auto& hint = root.add<wb::Label>("");
hint.setRichText(wb::RichText::parse("Press [prompt=A|E] to [b]open[/b] the [color=#F0C850]gate[/color]"));
auto& blurb = root.add<wb::Label>(description);
blurb.setWrap(true).setMaxLines(2);  // a third line becomes an ellipsis on the second
```

**Font warnings.** Every font diagnostic is located at the `@font`'s path string in the theme file (`ThemeFontRef::file`, `line` and `column`) and names the font file in its message, for example `themes/dark.wbtheme:3:15: warning: cannot read font file 'themes/brand.ttf'`. `loadFont` returns `std::nullopt` when it registered the font, or a message, which becomes a Warning at the `@font` in `ThemeFile::diagnostics()` and `onDiagnostics`; either way the font is not tried again, and later parses repeat the Warning while the font file is unchanged. `App::loadTheme`'s loader returns "the font file '<path>' was rejected" when `wb::text` rejects the bytes and "fonts need a loader: '<path>' is not loaded" when `wb::text` is not the Context's font provider. The warnings `ThemeFile` produces itself (an unreadable font file, a changed font file, no `loadFont` at all) are there too. A `loadFont` that throws gives an Error, and the theme is not applied.

**Transitions.** `transition` is a time in seconds. When a widget's state changes, its style animates to the new style over the target rule's `transition` (colours and floats interpolate; the optional fields snap half-way, except that a changed `skin` or `mark` cross-fades: the old image at full opacity, the new one over it, [skinning guide](skinning.md) section 6) along the target rule's `transition-ease` (`Style::transitionEase`, default `smoothstep`, the curve transitions have always used; any easing name of section 6, or `cubic-bezier(...)`). A part has its own `transition` and `transition-ease`. A theme change or a hot reload re-resolves without animating.

```wbtheme
Button:hover { background: mix(white, 8%); transition: 0.2; transition-ease: out-cubic }
```

Keyframe animations and the triggers that play them (`on-appear`, `on-disappear`, `on-enter`, `on-leave`) are section 6's `@animation`; the runtime is the [animation guide](animation.md).

**Switching themes, and following the system.** `Context::setTheme(theme)` re-resolves every widget at once. `Context::setTheme(theme, seconds)` blends every widget's style and part styles from the current look to the new theme's over `seconds` (Ease::OutCubic, whatever the styles' own `transition`); the layout values (padding, font size and family, border width) switch at the start, so layout runs once and only paint values blend. A `setTheme` during a blend starts from the blended values, and the window's background clear (`setClearBackground`) and widgets resolved for the first time use the new theme at once, so the blend does not fade the window behind the widgets. Under `Context::reducedMotion()` or a time of 0 or less it is a plain `setTheme`.

To follow the system's dark or light appearance, load both files and hand them over:

```cpp
auto& dark  = app.loadTheme("themes/dark.wbtheme");
auto& light = app.loadTheme("themes/light.wbtheme");
app.followSystemAppearance(dark, light, 0.25f);   // dark and light: wb::ThemeFile&
```

The matching theme applies at once, and every later change of `Context::systemAppearance()` switches with the given transition (0.25 s by default; reduced motion snaps). With the appearance `Unknown` (no system report, Linux without a desktop setting) the current theme stays. A hot reload of either file keeps being followed. Any explicit `loadTheme`, `Context::setTheme` (either overload) or `unloadTheme` of a followed file stops following and keeps the current theme, so load every file first. `unloadTheme` of a file that is not followed but is the current theme (it stayed current because the appearance was `Unknown`) keeps the following and shows the followed theme for the appearance (the dark one while it is `Unknown`). Without `wb::App`, `ctx.followSystemAppearance({dark.theme(), light.theme(), 0.25f})` does the same, with `nullptr` themes meaning `themes::dark()` and `themes::light()`, and `stopFollowingSystemAppearance()` ends it. A `Context::setTheme(theme, seconds)` is also the way to animate a switch the app makes itself, from a settings screen for instance.

**Reduced motion.** Under `Context::reducedMotion()` (the system's setting, or the app's `setReducedMotionOverride`) the state `transition`s above snap and keyframe animations jump to their end, except those started with `Animator::StartOptions::essential`; the [animation guide](animation.md), section 12, has the full rule (the [mobile guide](mobile.md), section 16, says where the setting comes from). Time-driven effects and animated skins keep moving.

## 5. Scoped themes

`Context::setTheme` sets the theme for every window. `Widget::setTheme` scopes a theme to that widget and its descendants, so one panel can look different from the rest. The theme switcher puts the opposite theme on its right panel:

```cpp
ctx.setTheme(useDark ? dark : light);
sampleRight->setTheme(useDark ? light : dark);
```

Both arguments can be a `ThemeFile::theme()`; the scoped widget then follows that file's reloads as well.

## 6. Theme files

A theme file is UTF-8 text with the extension `.wbtheme` (a leading byte order mark is skipped). Parse it from memory with `wb::parseTheme(source, options)`, or load it with hot reload through `wb::ThemeFile` or `App::loadTheme` (section 8). The example themes, `examples/theme_switcher/themes/dark.wbtheme`, `light.wbtheme` and `widgets.wbtheme`, are tested to resolve exactly like `themes::dark()` and `themes::light()` (plus two `Label` rules).

A small complete file (this one regenerates every built-in rule from a new `primary`):

```wbtheme
@base dark;
@tokens { primary: #E0457B; }
Button.primary { color: $on-primary }
```

### Lexical rules

- Whitespace is space, tab, CR and LF. Comments are `/* ... */` and `// ...` to the end of the line.
- An identifier is `[A-Za-z_][A-Za-z0-9_-]*`.
- A number is `-?[0-9]+(\.[0-9]+)?`: no exponent and no units (`12px` is an error). A percent is a number followed by `%`, and converts as `float(n) / 100.0f`, so `6%` is exactly `0.06f` and `12%` is `0.12f`. Numbers are parsed by hand and do not depend on the C locale.
- A colour is `#RGB`, `#RGBA`, `#RRGGBB`, `#RRGGBBAA` (any case), `white`, `black` or `transparent` (`#00000000`). These three names always lex as colours.
- A string is `"..."` with only two escapes: a backslash before `"` or before another backslash.
- `$name` refers to a token. A reference is accepted anywhere a literal of its type is, function arguments included.

### Statements

```
@base dark | light | editor-dark | editor-light | none;                first statement of the root file only
@tokens { name: value; ... }                known names set ThemeTokens; others are custom
@import "relative/or/absolute.wbtheme";     inlined at this position
@font "Family Name" "path.ttf";             registered through ThemeFileOptions::loadFont
@animation name { settings and keyframes }  a named animation (Animations, below)
@prompts family { control: skin; ... }      button-prompt icons (Button prompts, below)
selector-list { property: value; ... }      the ';' before '}' is optional
```

**`@base`.** The tokens start from `themes::darkTokens()` (`dark`, `none` and no `@base`), `themes::lightTokens()` (`light`), `themes::editorDarkTokens()` (`editor-dark`) or `themes::editorLightTokens()` (`editor-light`). With any of these four, the built-in rules are generated by `themes::fromTokens` from the **final** tokens and placed before the file's own rules, so `@tokens { primary: #E0457B; }` recolours every built-in widget wherever the `@tokens` block sits. With `none` (or no `@base`) the theme has no built-in rules, only yours. An `@base` after another statement, or in an imported file, is an error.

**`@tokens`.** The known names above set `ThemeTokens`. Their value types are fixed: colours for the palette, numbers for the number tokens and `font-family` a string, shadows `x y blur colour`, and `light: true;` or `light: false;`. Any other name is a custom token and keeps the type of its literal (colour, number, percent, string, shadow or identifier). A relative `mix(c, p%)` cannot be a token (give `mix` three arguments or use it in a rule). This is from the parser's tests:

```wbtheme
@tokens {
    primary: #FF0000;
    accent: $primary;
    pad: 5;
    radius-md: 9;
    font-family: "Inter Display";
    elevation-1: 0 2 4 #00000080;
    light: true;
    transition: 0.25;
    soft: $elevation-1;
}
Button { background: $accent; padding: $pad; radius: $radius-md; shadow: $soft }
```

A `$name` must be defined **earlier**. Tokens form one scope in the inlined text order, across imports: anything defined before the point of use is visible, including the importer's tokens before an `@import`, but a token defined after the `@import` is not visible inside it. Every known token is defined from the start (with the base tokens' values).

**`@import`.** The named file's text is inlined at that position. A relative path is resolved against the **importing** file's directory (`/` and `\` both separate; `X:` or a leading separator mark an absolute path), and `.` and `..` segments are normalised lexically, so `../common.wbtheme` from `t/a/one.wbtheme` is `t/common.wbtheme`. An import cycle, imports nested deeper than 16 files, more than 256 inlined files, an unreadable file and an `@import` with no file reader are errors.

**`@font`.** Records the family and the font path (resolved like an import). The parser only records it; `ThemeFile` loads it.

### Button prompts (`@prompts`)

`@prompts <family> { <control>: <value>; ... }` sets the icons `ButtonPrompt` draws, instead of its built-in glyphs (`Theme::setPromptIcon` in code).

- **Families:** `keyboard`, `touch`, `xbox`, `playstation`, `nintendo`, `gamepad` (a generic pad).
- **Controls:** `a b x y dpad-up dpad-down dpad-left dpad-right start back left-shoulder right-shoulder left-stick right-stick guide misc touchpad left-trigger right-trigger`, case-insensitive. `a` and the others name positions, so `a` is the south button on every pad. In `keyboard` the controls are `Shortcut` key names (`escape`, `enter`, `f5`), also case-insensitive. A key name that lexes as a number or punctuation (`"1"`, `"-"`, `"="`) must be written as a quoted string.
- **Values:** anything a `mark` accepts: `image()`, `image-set()`, an SVG, `texture()`, `frames()`. They are tinted by `mark-tint`. `none` is ignored (there is nothing to remove: the built-in glyph stays). A later entry for the same control wins.
- **Errors:** an unknown family is the Error `unknown prompt family '<x>'` (its block is skipped) and an unknown control the Error `unknown prompt control '<x>'`, each at its line. Like every theme-file Error they stop the theme from loading, but parsing continues, so later diagnostics are reported in the same pass.

```wbtheme
@prompts xbox { a: image("xbox-a.png", 2x); left-trigger: texture("ui/lt"); }
@prompts keyboard { escape: image("esc.png"); "1": image("one.png"); }
```

### Selectors

`Type`, `.tag`, `Type.tag` and `*`, each optionally followed by `::part` and then any number of `:state`. A comma separates a selector list: the block applies to each selector. There are no descendant selectors (no spaces inside a selector), at most one tag, and the `::part` comes before the `:states`.

```wbtheme
Button.danger:hover:focus { radius: 7 }
Checkbox::indicator:checked { radius: 2 }
* { font-size: 13 }
.muted { color: #888 }
Checkbox, Radio::indicator:pressed, .x { radius: 3 }
```

An unknown state (`Button:hovered`) is an error. Specificity and ties are section 2's: `*` has specificity 0, ties go in file order.

### Properties

| Property | Value | Style field |
|---|---|---|
| `background`, `color`, `border-color` | a colour, `mix(c1, c2, p%)` and `alpha(c, p%)` (absolute), or `mix(c, p%)` (relative) | background / foreground / border (`backgroundMix` / `foregroundMix` / `borderMix` when relative) |
| `border-width`, `radius`, `font-size` | number | borderWidth / radius / fontSize |
| `transition` | number (seconds) | transitionSeconds |
| `transition-ease` | an easing name or `cubic-bezier(x1, y1, x2, y2)` (Animations, below) | transitionEase |
| `on-appear`, `on-disappear`, `on-enter`, `on-leave` | an animation defined earlier, or `none` (clears one a less specific rule set) | triggers.appear / disappear / enter / leave (`onAppear` / `onDisappear` / `onEnter` / `onLeave`) |
| `padding` | 1, 2 or 4 numbers in CSS order (top right bottom left; 2 numbers are vertical then horizontal) | padding (`Insets`) |
| `shadow` | `none`, `x y blur colour`, or a shadow token | shadow / clearShadow |
| `skin`, `mark`, `focus-ring-skin` | `none`, an image (section 7), or `nine-slice(<image>, slices)` with 1, 2 or 4 slice numbers in CSS order | skin / mark / focusRingSkin, and clearSkin / clearMark / clearFocusRingSkin (`region` from x y w h) |
| `skin-tint`, `mark-tint` | a colour, or `none` (white: no tint) | skinTint / markTint |
| `skin-fit` | `stretch`, `reveal`, or `none` (stretch) | skinFit |
| `image-rendering` | `smooth`, `pixelated` (nearest sampling), or `none` (smooth) | imageFilter |
| `overscroll` | `platform` (the default: `GestureSettings::overscroll`), `none`, `bounce` or `stretch`: a ScrollArea's look past its content's end under a touch pan or a fling. Snaps at the middle of a transition. An unknown word is an Error: the file is rejected and the last good theme stays. See the [gestures guide](gestures.md), section 7 | overscroll (`Overscroll::Platform`, `Off`, `Bounce`, `Stretch`) |
| `font-family` | string | fontFamily |
| `font-weight` | a number from 100 to 900 (clamped and rounded), `normal` (400) or `bold` (700) | fontWeight |
| `font-style` | `normal` or `italic` | fontItalic |
| `line-height` | a multiplier of the font's line height (below 0 counts as 0), or `normal` (0: the font's own) | lineHeight |
| `letter-spacing` | layout units added after each cluster (negative tightens), or `normal` (0) | letterSpacing |
| `text-outline` | `none`, or `width colour` (a width below 0 counts as 0, which draws none) | textOutline / clearTextOutline |
| `text-shadow` | `none`, `x y [blur] colour` (a blur below 0 counts as 0), or a shadow token | textShadow / clearTextShadow |
| `focus-ring` | `none`, or `width offset colour` | focusRing (`none` is a transparent colour) |
| `glow`, `outline`, `shadow-shape`, `tint`, `desaturate`, `dissolve`, `shine`, `wobble`, `ripple`, `pulse`, `backdrop-blur`, `shader`, `isolate`, `effects` | Effects: see the [effects guide](effects.md), section 2, for each one's values. Every slot property also takes `none`; `effects: none` clears them all | effects (`StylePatch::spread`, `colorEffect`, `deform`, `backdrop`, `shader`, `isolate`; `clearSpread` .. `clearShader`, `clearEffects`) |

Padding forms:

```wbtheme
A { padding: 1 2 3 4 }
B { padding: 6 12 }
C { padding: 5 }
D { padding: 2 0; }
```

Within one block a later declaration of the same property wins. The grammar has no arithmetic: `widgets.wbtheme` writes the paddings with `$panel-pad`, `$control-pad-x`, `$control-pad-y`, `$item-pad-x` and `$item-pad-y`; the Dropdown's right padding stays the literal 32 (the arrow's room), as in the built-in rules.

### Animations

An `@animation` block defines a named keyframe animation; rules play it through the trigger properties:

```wbtheme
@animation pop-in {
    duration: 0.3;          // seconds, required, > 0
    delay: 0.05;            // default 0
    repeat: 2;              // a whole number up to 1000000, or infinite; default 0
    yoyo: true;             // every odd iteration backwards; default false
    fill: revert;           // hold (keep the last values) or revert; default hold
    ease: out-back;         // the keys' default easing; default smoothstep
    stagger: 0.04;          // > 0: plays on each visible child instead, child i offset by i * 0.04 s
    from, 0% { opacity: 0; scale: 0.8; translate-y: 20% }
    60%      { scale: 1.05; ease: in-out-quad }
    to       { opacity: 1; scale: 1; translate-y: 0 }
}
Panel.menu   { on-appear: pop-in; on-disappear: fade-out }
Button:hover { on-enter: wiggle; on-leave: settle; transition-ease: out-cubic }
Menu, Popup, Tooltip, Toast, Dialog { on-disappear: fade-out }   // overlay exits: opt-in per type
```

**Keyframes.** A keyframe selector is a comma-separated list of percents (0% to 100%), `from` (0%) and `to` (100%). An offset named more than once (in one list or in several blocks) is one keyframe, and a later declaration of a property there wins. Each property becomes one track (start 0, the animation's duration). A property with no 0% key starts from its current value (so it continues from where an interrupted animation left it), and one with no 100% key returns to its underlying value, as in CSS: the value from before the animation started, or, when it interrupted another animation of that property, from before that one started (so a pop-in closed and reopened half way still ends at full size, never at the half-finished value). A key's `ease` shapes the segment from that key to the next; keys without one use the block's `ease`.

**Animatable properties** (in keyframes):

| Property | Value |
|---|---|
| `translate: x y`, `translate-x`, `translate-y` | numbers are layout units; a percent is a fraction of the widget's own width (x) or height (y) |
| `scale: s` or `scale: sx sy`, `scale-x`, `scale-y` | numbers |
| `rotate` | number (degrees, clockwise) |
| `origin: fx fy` | numbers or percents: the fraction of the bounds that scale and rotation pivot on (default 50% 50%) |
| `opacity` | number or percent |
| `background`, `color`, `border-color` | absolute colours: literals, tokens, `mix(a, b, p%)`, `alpha(c, p%)`; a relative `mix(c, p%)` is an Error |
| `radius` | number |
| `x-<name>` | number: the host property `<name>` (`Widget::setAnimatableProperty`) |
| `effect-amount`, `spread-radius`, `spread-strength`, `deform-amplitude`, `deform-phase`, `backdrop-radius`, `shader-param-<n>` (n 0 to 15) | numbers (`effect-amount` also a percent): the effect fields of the widget's set slots ([effects](effects.md), section 3) |
| `effect-color` | an absolute colour: the colour effect's `color` |
| `skin-tint` | an absolute colour: the widget's own `skinTint` (`SkinTint`) |
| `skin-frame` | number: the frame of the widget's own sprite sheet, floored and clamped (`SkinFrame`) |
| `ease` | that keyframe's easing |

Transforms, opacity, the style values and the effect values never relayout ([animation](animation.md), sections 1 and 7). An effect value replaces its field (it is absolute, not an offset) and applies only while that slot is set.

**Easing names:** `linear`, `smoothstep`, `in-quad`, `out-quad`, `in-out-quad`, `in-cubic`, `out-cubic`, `in-out-cubic`, `in-back`, `out-back`, `in-out-back`, `out-elastic`, `out-bounce`; CSS's `ease`, `ease-in`, `ease-out` and `ease-in-out` (the beziers (0.25, 0.1, 0.25, 1), (0.42, 0, 1, 1), (0, 0, 0.58, 1) and (0.42, 0, 0.58, 1)); and `cubic-bezier(x1, y1, x2, y2)`, whose x values must be from 0 to 1 (the y values may overshoot).

**Triggers.** `on-appear` plays when the widget becomes visible in a window, `on-disappear` as an exit when its own `setVisible(false)` or `remove()` hides it (the toolkit's own hides and removals skip exits, except the overlay closes: a `Popup`, `Menu`, `Dialog`, `Toast` or `Tooltip` whose own type or tag is given an `on-disappear` plays it when it closes, and a rule for every widget does not count), `on-enter` when a state change brings in a style that names a different enter animation, and `on-leave` when a state change leaves a style whose leave animation the new one does not name. So `Button:hover { on-enter: wiggle; on-leave: settle }` plays `wiggle` when hovered and `settle` when the hover ends. A repeating enter (`repeat: infinite` or any count) stops and reverts when its state is left, after the leave has taken what it animates: `Button:hover { on-enter: pulse }` pulses only while hovered. A looping animation on a hidden widget requests no redraws. The full rules are in the [animation guide](animation.md), section 9. Triggers read the resolved style of the widget's state, never an interpolated one.

**Names.** An animation must be defined before a rule names it, as tokens are (one scope in inlined order, across imports). Names are unique per parse: a second definition is an Error, except the same file imported twice (the same block at the same file, line and column), whose first definition stands. The parsed theme holds every animation by name (`Theme::animation(name)`, `animationNames()`), so code can start one that no rule names. The built-in themes define no animations and no triggers.

**Limits.** A parse holds at most 1024 animations and 65 536 keys in all; an animation has at most 256 distinct keyframe offsets and animates at most 64 properties; one keyframe list names at most 256 offsets. Each is an Error, reported once. The key budget keeps a parse's memory and work linear in the source (one known exception: a declaration that only overwrites an existing value is not budgeted; linear, about 1 s per MB of such declarations).

### Diagnostics

Every problem is a `ThemeDiagnostic {severity, file, line, column, message}`. Lines and columns are 1-based and columns count bytes (after a BOM). `format()` gives `<file>:<line>:<column>: error: <message>` (or `warning:`), and `<file>: error: <message>` for a problem with a whole file (line 0, such as an unreadable theme file). For example, this (from the parser's tests):

```cpp
wb::ThemeParseResult r = wb::parseTheme("A { radius: ; }\nB { radius: 2 }");
// r.diagnostics[0].format() == "<memory>:1:13: error: expected a number"
```

- An **unknown property** is a Warning and the declaration is skipped.
- Everything else is an **Error**: a syntax error, an unknown state, at-rule, token or `@base` value, a wrong value type or count, a relative mix in `@tokens`, an image without a resolver, an unreadable import or image, an import cycle.
- After an Error the parser skips to the next `}` (or the end of the statement) and continues, so one run reports several problems. Inside `@tokens` it skips only the failed definition (to its `;`), so the later tokens are still defined; after an `@tokens` Error a reference to an undefined token is not reported again. A string's bad escape, control character or invalid UTF-8 is reported at that byte. It stops collecting after 50 diagnostics (the first Error is always kept).
- Names quoted from the source in a message (properties, tokens, states, functions, animations and the like) are cut to 64 bytes. File paths are quoted in full, for example the joined path in `cannot read`, `cannot import`, `cannot load image`, `import cycle`, `is outside the theme root`, the `threw` messages of the read and image callbacks, and the font messages.
- **Effects** add the Warnings `effect slot <slot> set twice` (a second property of one slot in one rule; the later wins) and `unknown shader '<name>'` (the declaration is ignored; shader names resolve when the theme is parsed, so register them first), and the Error for more than 16 shader parameters ([effects](effects.md), section 2).
- **Animations** add these Errors: `unknown animation '<name>'`, `animation '<name>' is already defined`, `an @animation needs a positive duration`, `a keyframe must be a percent from 0% to 100%, 'from' or 'to'`, `unknown easing '<name>'`, `expected an easing name`, `cubic-bezier x values must be from 0 to 1`, `expected a number`, `a relative mix() cannot be animated`, `delay cannot be negative`, `stagger cannot be negative`, `expected a whole number from 0 to 1000000, or infinite`, `expected true or false`, `expected hold or revert`, `'<property>' goes inside a keyframe (a from, to or percent block)`, `expected an animation name or none`, `expected an animation name after @animation`, `'none' cannot name an animation (it clears a trigger)`, and the limits: `too many animations (more than 1024)`, `an @animation has too many keyframes (more than 256)`, `a keyframe list names more than 256 offsets`, `an @animation animates too many properties (more than 64)`, `too many animation keys (more than 65536)`. And these Warnings (the item is skipped): `unknown animation property '<name>'`, `unknown animation setting '<name>'`. An animation whose block had an Error is still known by name, so the rules naming it add no further Errors (the parse fails anyway).
- `ThemeParseResult::ok()` means no Error. A result that is not ok has **no theme**. Warnings do not stop a theme from loading.

## 7. Images: skins, marks, densities and SVG

The [skinning guide](skinning.md) covers what skins do (parts, marks, tints, per-state cross-fades, code skins, flipbooks, the texture resolver). This section is the theme-file syntax. A **skin** draws a part's box as a nine-slice from a texture, a **mark** draws its glyph, and a **focus-ring-skin** its focus ring:

```wbtheme
Button { skin: nine-slice(image("btn.png", 36, 0, 12, 12), 4) }
Panel { skin: nine-slice(image("panel.png"), 1 2 3 4) }
Panel.plain { skin: none }
Checkbox::indicator:checked { mark: texture("ui/tick"); mark-tint: #40C060 }
Button:focus { focus-ring-skin: nine-slice(image("ring.png"), 3) }
```

`skin`, `mark` and `focus-ring-skin` take the same values: `none` (which removes an image a more general rule set), an image, or `nine-slice(<image>, slices)` with 1, 2 or 4 slice numbers in CSS order (`1 2 3 4` is top 1, right 2, bottom 3, left 4). A bare image is a nine-slice with no slices: the whole image stretches.

**The image values:**

- `image("path"[, x, y, w, h][, <d>x])` names a PNG, JPEG or SVG file, resolved against the directory of the theme file that contains it. `x, y, w, h` is a sub-rectangle (an atlas entry): the `region`.
- `texture("name"[, x, y, w, h][, <d>x])` names a texture the host resolves (`ThemeParseOptions::resolveTextureName`; ThemeFile uses `Context::resolveTextureName`, once per name per parse). Its region is relative to the resolved region, and its density multiplies the resolved one. An unknown name, or a parse with no Context resolver set, is the Warning "unknown texture '<name>'", and **the skin is kept**: it draws nothing until the name resolves (a `Context::refreshTextureName`, or a resolver set later), without a theme reload. Without a resolver option, `parseTheme` gives the Error "texture() needs a texture resolver (none was given)"; a resolver that throws is the Error "texture resolver threw: <what()>".
- `image-set(image(..., 1x), image(..., 2x), ...)` loads only the entry with the smallest density at or above `ThemeParseOptions::imageScale` (ThemeFile: `Context::largestWindowScale()`), else the largest. An entry without a density is 1x. `texture()` entries are allowed too.
- `frames(<image>, count, fps[, columns[, gap]][, loop | once])`: a sprite sheet whose first frame is the image's region, `count` frames, `columns` per row (0 means one row), `gap` between frames, at `fps` frames per second, looping (the default) or once. The count is a whole number from 1 to 1024; columns and the gap are whole numbers, clamped to 0 to 1024 and 0 to 4096. A fraction is the Error "expected an integer". It can go inside `nine-slice`: `nine-slice(frames(texture("ui/fire", 0, 0, 8, 8), 8, 10, 4), 3)`.
- **Densities.** `2x` is texture pixels per layout unit: art with twice the pixels of its size on screen. The number unit `x` is allowed only in `image()`, `texture()` and `image-set()`; anywhere else it is the Error "a density (2x) is only allowed in image(), texture() and image-set()".
- `nine-slice`, `image`, `image-set`, `texture` and `frames` in any other property are the Error "<name>() is only allowed in skin, mark and focus-ring-skin values".

**Units.** For `image()` (and `image-set()` entries) the region, the slices and the frames gap are in **1x image units**, multiplied by the image's total density (the raster density, such as an SVG's scale, times any written `Nx`) into texture pixels. So `nine-slice(image("a@2x.png", 0, 0, 16, 16, 2x), 4)` takes the 32 x 32 pixel entry at the origin with 8-pixel corners, drawn 4 layout units wide, and one theme draws the same art at every scale and from every `image-set` entry. For `texture()` names the region and the gap are in the **resolved texture's pixels**, relative to its resolved region, and the slices are multiplied only by the written density into texture pixels; the resolved density applies when the skin is drawn, so the corners measure `slice / resolved density` layout units (so with no written density and a resolved density of 1, a slice is a texture pixel and a layout unit at once).

**The companion properties:** `skin-tint` and `mark-tint` (a colour multiplying the texels, `none` for white), `skin-fit` (`stretch` lays a fill part's skin over its value, `reveal` over the whole part, clipped to the value) and `image-rendering` (`smooth`, or `pixelated` for nearest sampling). They cascade on their own, so `Button:hover { skin-tint: #FFE0A0 }` tints whatever image a more specific rule chose.

**Crispness.**

- **The inset rule.** A nine-slice cell edge on the region's outer border that lies inside the texture (an atlas neighbour, or the next frame of a sheet) is inset by half a texel when the cell is scaled, so no bilinear sample reaches the neighbour at any magnification, or at minification up to 2x. Edges on the texture's own border are never inset, and a cell drawn 1:1 keeps exact uvs. So atlas entries and sheet frames need **no padding or extruded borders** between them; only art shown smaller than half its size still wants a gap (or an `image-set` entry nearer its size).
- Art drawn at its own density is texel-exact; give each scale its art with `image-set`, or use SVG.
- `image-rendering: pixelated` is texel-sharp at whole-number scales and gives uneven texel widths at fractional ones.

**SVG at scale.** `decodeImage(bytes, svgScale)` decodes PNG, JPEG and SVG to straight-alpha sRGB RGBA8. An input is SVG when its first byte after an optional UTF-8 byte order mark and white space is `<` (with or without an XML declaration, comment or DOCTYPE); anything else is PNG or JPEG. Inside a ThemeFile, SVGs are rasterised at `Context::largestWindowScale()` (the largest `dpiScale * userScale` over the windows, 1 without windows), with that density, so they draw texel-exact there. When that scale changes, `Context::windowScalesChanged` is emitted inside `update()` before styles, and a ThemeFile whose last parse used an SVG or an `image-set` parses again: a reload (with `reloaded` emitted and the usual retire rule), so the same update paints crisp. That reload re-reads its files inside `update()`; if decoding fails at the larger scale (an SVG past the size limits), the previous theme stays. A host `ThemeFileOptions::imageLoader` is asked at that scale too (`ImageRequest::svgScale`), and its images draw at the density it reports; a theme with loader images parses again when the scale changes. `parseTheme` alone takes whatever its `resolveImage` returns. Outside a theme, load an SVG yourself with `loadImage(ctx, bytes, svgScale)`, whose `ImageAsset::size()` is in layout units, as the theme switcher does for its logo (`wb::sdl3::readFile` is declared in `<widgetbox/sdl3.hpp>`):

```cpp
if (std::optional<std::string> svg = wb::sdl3::readFile(dir + "/logo.svg"))
    logo = wb::loadImage(ctx, std::as_bytes(std::span(*svg)), 2);
```

An `ImageAsset` owns its texture: destroy it before its `Context`.

**The host loader.** `ThemeFileOptions::imageLoader` (`ImageLoader`: `std::expected<LoadedImage, std::string>(const ImageRequest&)`) replaces decoding for theme images. The request has the joined path, so a host can read images from its own packaging, and `svgScale`, the raster scale for an SVG. The result is the pixels and their `density` (texture pixels per layout unit: `svgScale` for an SVG rasterised at it, 1 for a plain bitmap), or a message, which becomes an Error at the image and keeps the previous theme:

```cpp
opts.imageLoader = [](const wb::ImageRequest& req) -> std::expected<wb::LoadedImage, std::string> {
    std::optional<std::vector<std::byte>> bytes = myPack.read(req.path);  // the host's packaging
    if (!bytes) return std::unexpected("not in the asset pack");
    std::optional<wb::DecodedImage> img = wb::decodeImage(*bytes, req.svgScale);
    if (!img) return std::unexpected("cannot decode");
    // decodeImage rasterised an SVG (detected by content, not name) at svgScale.
    return wb::LoadedImage{std::move(*img), wb::isSvgImage(*bytes) ? req.svgScale : 1.f};
};
```

Change detection still hashes each image path through `ThemeFileOptions::read`: if `read` cannot open a path your loader resolves, that image is not watched, and edits to it need `ThemeFile::reload()`.

**Limits and trust.**

- **A theme file can read any file the process can.** `@import`, `image()` and `@font` take absolute paths and `..` segments, so developer themes can share files across directories, and a diagnostic may quote names of up to 64 bytes from a file that is not a theme (and the paths it names in full). Load only theme files you trust, or confine them: with `ThemeFileOptions::root` (or `ThemeParseOptions::root`) set to a directory, any joined path outside it, compared lexically after normalisation, is the Error "'<path>' is outside the theme root '<root>'" and is not read. Give the root in the same form as the theme path (both relative to one directory, or both absolute). Symbolic links are not resolved.
- Only regular files are read: a directory, a FIFO or a device such as `/dev/zero` is "cannot read" (checked before opening, so nothing blocks). Each file is at most `ThemeFileOptions::maxFileBytes` (default 64 MiB, `wb::kDefaultMaxFileBytes`); a larger one is "cannot read" too. `readFileBytes` and `sdl3::readFile` stop reading at the cap.
- Each image side is at most 16384 px and the area at most 64 M px. An SVG source is at most 1 MiB, and an SVG whose rasterising is estimated above about 0.6 s (at -O2 on a desktop) is refused. A larger, refused, empty or corrupt image gives no image; the theme then has the Error "cannot load image".
- Decoding is bounded against the known pathological inputs (zlib bombs, SVG dash, flatten, crossing-edge and per-shape pass blow-ups, gradient-stop copies and oversized sources). The limits are listed at `decodeImage` in `image.hpp`.
- **Theme images are expected to be trusted developer assets.** `ThemeFile` decodes them on the UI thread, so a slow or hostile image stalls the frame.
- **Decode untrusted images off the UI thread.** `decodeImage` is safe on any thread: call it on a worker, then upload with `ImageAsset` (or `loadImage`) on the UI thread.
- **Residual risk.** The SVG cost estimate is calibrated on one desktop at -O2, not proven, so an unknown pathological SVG may still take seconds or a few hundred MB, and a slow device scales every time up. A valid 64 M px PNG or JPEG takes seconds and over 1 GB. The vendored decoders (stb_image and nanosvg) are not fuzzed beyond the project's own runs.
- Large SVGs fit below the PNG area limit (a full-size fill fits up to about 5000 x 5000 px). If a real asset needs more, raise `kMaxCost` in `src/core/image_decode.cpp`.

## 8. Hot reload

```cpp
wb::ThemeFile& file = app.loadTheme("themes/dark.wbtheme");
```

`App::loadTheme` creates a `ThemeFile`, makes its theme the Context's theme, and keeps the file alive until `App::unloadTheme(file)` or the App's end. `unloadTheme` destroys the file (its poll timer and textures); if its theme was the Context's theme, the Context falls back to `themes::dark()` (or, while it follows the system appearance with other files, to the followed theme), so set another theme first to choose. With `watch` on (the default), saving the file, an import, an image or a font updates the running app, 0.25 to 0.5 s after the save. The ThemeFile does not use OS file notifications: a Context timer **polls the content** every `pollSeconds` (default 0.25), so it works the same on every desktop.

**How a poll works.** `poll()` reads every file the last parse read (the root, its imports, its images and its fonts; after a failed parse, also the last good parse's files, so a fix to either the new import or the old one is seen) and hashes the bytes (FNV-1a 64; a missing file has its own value). A changed set is applied only once the **same** set has been seen on two consecutive polls (the stability rule), so a half-saved file is never applied, and the parse then uses exactly the bytes that poll read.

**Caveats of the stability rule.**

- A writer that **stalls** for longer than a poll interval leaves a half-written file looking stable. If that content parses, it is applied; the finished file is applied by the polls after it.
- A file that the new parse reads for the **first time** (for instance a newly added `@import` or image) is read at that moment and is not stability-checked: if it is half-written, the parse may fail (the previous theme is kept) or apply it, and its next stable content is applied by later polls.
- Saving by writing to a temporary file and renaming it avoids both.

**Cost.** Each poll reads and hashes every watched file: about 1 to 2 ms per MB on a desktop with the files cached (more on a slow disk), and it holds the bytes only on a poll that may parse. With large images or fonts, set `watch = false` (and call `reload()` on demand) or a larger `pollSeconds`. The poll timer also wakes the standalone loop, which is acceptable for a development feature.

**Errors.** A failed parse (any Error) keeps the previous theme, sets `ok()` false and reports through `diagnostics()` and `onDiagnostics`, once per distinct content: polling the same broken content again does not call it again. If the very first parse fails, the theme holds `themes::dark()`'s content, so the app runs while the file is fixed. `App::loadTheme` also logs the diagnostics through SDL (`SDL_LogError` for an Error, `SDL_LogWarn` for a Warning, as `ThemeDiagnostic::format()`) each time `onDiagnostics` would fire (so once per distinct content), then calls your `onDiagnostics` if you set one. The theme switcher shows the first diagnostic in a status label:

```cpp
std::string statusText(const wb::ThemeFile& dark, const wb::ThemeFile& light) {
    for (const wb::ThemeFile* f : {&dark, &light})
        if (!f->diagnostics().empty()) return f->diagnostics().front().format();
    return "Theme files OK - edit themes/*.wbtheme to restyle live";
}
```

**Running animations.** On a successful reload, every running animation a trigger started is restarted in the next update with the reloaded theme's animation of the same name at the same elapsed time, so retuning a looping animation's timing or keyframes shows at once without a restart. One whose name the new theme no longer defines stops, its values reverted. A failed reload keeps the previous theme, and the running animations keep running. Animations started from code are never touched. The same holds for `setTheme`, `setTag` and a switch to another theme (`themes::dark()` defines none, so switching to it stops the theme's animations with their values reverted).

A successful reload emits `ThemeFile::reloaded` and updates `file.theme()` in place with `Theme::assign`, so `ctx.setTheme(file.theme())` and any scoped `setTheme` follow the file.

**Theme changes.** Code that sizes things from text it measures itself listens to `Context::themeChanged` rather than to one file: it is emitted once per update, after the styles are resolved and before layout, whenever a theme changed (`setTheme` on the Context or a widget, a reload, an in-place edit of a theme in use) or fonts were added or replaced. Before it, each affected widget's protected `Widget::themeChanged()` runs, parents first, so a custom widget drops its font-dependent caches there. Popup content follows its anchor's theme. A size changed in either is laid out in the same update. Skin textures replaced by a reload are destroyed only during the next `Context::update()`, which also re-resolves every widget before anything paints again, so no frame, painted or prepared, draws a destroyed texture.

**Phones.** There is no hot reload on Android and iOS: `App::loadTheme` forces `watch` off when `mobile()`. `App::loadTheme` reads files through `sdl3::readFile` (`SDL_IOFromFile`, capped at `maxFileBytes`), which reads Android APK assets and iOS bundle resources by relative path, and the theme paths are normalised lexically because Android assets reject `.` and `..` segments. Getting the theme files and images into the APK or app bundle is the app's job (`wb_add_app ASSETS`; see the [packaging guide](packaging.md), and the game UI example packages its `game_ui.wbtheme` that way). The mobile loading path is not yet exercised on a device by the project's smoke tests; treat it as unverified until your app has run it.

## 9. ThemeFile lifetime rules

- `ThemeFile::theme()` returns one `std::shared_ptr<Theme>` for the ThemeFile's whole life.
- **Destroy a ThemeFile before its Context**, and render no frame afterwards while widgets still use its theme: the theme then names destroyed textures, which draw nothing. A ThemeFile owns the textures its skins use. `wb::App` destroys its ThemeFiles right before its Context, so a `ThemeFile&` from `App::loadTheme` is valid until `App::unloadTheme` destroys it or the App is destroyed. A widget scoped with `Widget::setTheme(file.theme())` must get another theme before `unloadTheme`.
- A ThemeFile may be destroyed from its own `reloaded` slots and from `onDiagnostics`. The other callbacks (`read`, `imageLoader`, `loadFont`) must not destroy it or call `reload()` or `poll()`.
- UI thread only. `parseTheme` itself touches no Context and no files except through its `read` and `resolveImage` options.

See also: [phones guide](mobile.md), [gestures guide](gestures.md), [accessibility guide](accessibility.md) and [packaging guide](packaging.md).
