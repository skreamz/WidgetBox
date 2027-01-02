# Final gap audit before 1.0

Date: 2026-12-31, on main at fecfee45. Follows `2026-12-20-v1-gap-audit.md` (gaps 1 to 52).

**Method:** four independent read-only audits (the first list, ordinary apps, games and phones, the
examples). Each gap below was then checked against the code by reading; nothing was run.

**The first list:** of gaps 1 to 52, 51 are closed. Gap 21 is closed for table columns only, and its
wrapping row is gap 63 here. Batch 4's "max length for screen readers" was never built (gap 57).

The user agreed on 2026-12-31 to fix all 33 before 1.0.

## Batch 13: hard to change after 1.0

| # | Gap |
|---|---|
| 53a | An input capture can't take mouse buttons, the wheel, Shift, Ctrl, Alt or most keypad keys; no physical key; no widget to rebind a key. **Done in batch 13** (8ecdc549, e5ffea70 (capture), 44a3a872 (`InputBinding`, `KeyBindingButton`), 47b27010) |
| 53b | SDL_GPU: a float target gets sRGB-encoded colours, and white has no brightness setting (Vulkan does both right). **Done in batch 13** (cd1988d5) |
| 53c | No accessibility role for a heading or a link. **Done in batch 13** (bab396c8) |
| 53d | TimeField can't be empty and has no range. **Done in batch 13** (fd365730, 54edf4aa) |
| 53e | TextField has no context menu and no public cut, copy, paste, undo or redo. **Done in batch 13** (f5c6eb6b, c4d96528 (`Window::performEdit`)) |
| 53f | A disabled widget shows no tooltip. **Done in batch 13** (42949bff) |
| 53g | Reported: wrapped plain Arabic text can put a letter's dots on the next line. **Done in batch 13** (8212712d) |
| 53h | Reported: a touch drag that starts on a disabled widget scrolls nothing. **Done in batch 13** (4e4bf24d) |

## Batch 14: text, forms and controls

| # | Gap |
|---|---|
| 54 | Checkbox, Radio and Switch text can't wrap. **Done in batch 14** (699d9a02, d00e9060) |
| 55 | TextEdit can't set the phone keyboard's options. **Done in batch 14** (c46314d2, with `setEnterSubmits`) |
| 56 | TextField has no signal for a finished edit. **Done in batch 14** (249fe3e8, a0a34b67, 1bd4fb64) |
| 57 | A max length isn't told to screen readers. **Done in batch 14** (7a4b65b0) |
| 58 | NumberField has no suffix. **Done in batch 14** (895e9067, 8c8d2e40) |
| 59 | No way to append a line to a TextEdit used as a log. **Done in batch 14** (c46314d2) |
| 60 | Slider: no signal at the end of a drag, no app-made spoken value. **Done in batch 14** (ec0c91d5, 11c959a3, 28e4bbc4, d7aaa2c5 (Windows)) |
| 61 | Dropdown has no type-ahead. **Done in batch 14** (dc195d81) |
| 62 | Single entries of Dropdown, ComboBox, TabBar and lists can't be disabled. **Done in batch 14** (dc195d81, 59605833 (entries and tabs), 014825e6, 11be0acd (rows)) |
| 63 | No row that wraps children of different widths. **Done in batch 14** (f64acda3 (`WrapRow`)) |
| 82 | Reported: wrapped text breaks inside Korean words; no setting keeps them whole (off by default). **Done in batch 14** (6d9ecc11) |
| 83 | Reported: a text that doesn't fit can only be cut; no setting shrinks it first, down to a least size (off by default). **Done in batch 14** (85458453, d2089a12) |
| 84 | Reported: no function keeps a piece of text, such as a sum or "+2", left to right in a right-to-left sentence; the languages guide doesn't explain it. **Done in batch 14** (e316ee4d, 37d061b7) |

## Batch 15: editors and data

| # | Gap |
|---|---|
| 64 | Item views can't scroll to a key |
| 65 | PropertyGrid can't commit an entry still being typed |
| 66 | Commands have no owner that removes them |
| 67 | DockSpace offers no show and hide commands for its panels |
| 68 | A dialog's answer can't be tied to the life of what asked |
| 69 | The undo verb can't stand after the entry's name |
| 70 | No public number formatting for a Region |
| 71 | No filtered item model |
| 72 | No file write in the core beside `readFileBytes` |

## Batch 16: games and hosts

| # | Gap |
|---|---|
| 73 | `wb::App` on Vulkan can't enable device features or extensions |
| 74 | ScreenStack's Back rule is for the whole stack, not per screen |
| 75 | An embedded SDL host can't use the phone's file picker |
| 76 | The Vulkan renderer's warnings go only to stderr |
| 77 | One texture resolver per Context, so each app writes its own name table |
| 78 | No widget shows a world screen's texture (hud_demo draws a stand-in) |
| 79 | No back paddles and no custom or hidden cursor |
| 80 | A host must know which SDL_GPU device features to turn off for Mali |
| 81 | Reported: `wb_add_app` has no option for extra Gradle dependencies or Java source folders |

## Batch 17: the examples

Twelve places repeat what the library already offers, and some code and comments are out of date.
What a batch above touches moves with that batch; the rest moves here. The audit is run again after it.

## Not decided

The user goes through these one by one after the gaps above:

- links inside text, and selecting a Label's text
- HDR game scenes in `wb::App`, and one public scene format
- a date type and a Switch editor in PropertyGrid (apps can add their own today)
- names that differ between similar widgets (`selected`, `currentIndex`, `current`, `checked`;
  `edited` and `changed`)
- setters of TextField that return `TextField&` on ComboBox and NumberField
- found while building batch 13: a pad's Down skips a wide widget right below a narrow one (a first try
  changed how ComboBox behaves, so the game menu example still widens a switch); a ButtonPrompt can't keep an
  app's InputBinding beside its Command; a ToolButton doesn't ask its command's updater by itself
  (editor_shell polls); a ToolButton can't be reached by the arrow keys and still leave the focus alone on
  a click
- a built-in rule for muted text; an icon widget; a weak handle to a widget; an extra condition on a
  bound undo command; a word-at-position helper in `widgetbox::code`
- type-ahead for letters outside A to Z and digits (é, Cyrillic, Korean), in lists and in a Dropdown

## For the bug review

- A sticky drag doesn't hold back focus tooltips (fixed in batch 13, which works on tooltips anyway).
- Without the text library the dashboard's FlowGrid is not where it was after a turn to right-to-left and
  back, and dragging the corner of editor_shell's file dialog doesn't resize it. Nine more example checks
  fail there, most of them because they expect Inter's sizes.
- `app_vulkan.hpp` offers `renderToImage`, which needs a Frame that an App user can't get
  (fixed in batch 13: the comment no longer offers it).
- README.md gives two download sizes for SDL (15.6 and 15.7 MB; fixed in batch 13).
- Found in batch 13's reviews, all rare:
  - A captured mouse press whose Up was lost is ended by handlers that may open a dialog; the press that
    follows is still taken, although the capturing button can't be reached any more.
  - A capturing button in a `WorldScreen` is judged by its own window only, not by a modal in the window
    that hosts it.
  - Two tests are weaker than their names: what a layout hides ending a capture, and another finger that
    drags before the layout brings the touch edit bar back.
  - `Context::routeEvents` keeps an iterator over the windows while user code runs that could make one.
  - AT-SPI: the first change of a text may go untold after a reader was turned off and on while something
    else kept the tree.
  - A plain press released over an overlapping window leaves the hover in the window it began in.
  - A drop handler that opens a native dialog may leave the widget behind it hovered (by reading only).
  - `TextEdit` doesn't draw a mark that reaches into view from the row just outside it.
  - `layout.cpp`'s `resolveBox` allocates a vector at each arrange.
- Found in batch 14, all older than it, by reading only:
  - On Linux, Windows and macOS no event tells a screen reader that only a widget's description changed.
  - An app's own accessible description hides the invalid reason.
  - Two fingers on two controls of a `ColorPicker`: when the first one lifts, or Escape is pressed, the second one's
    edit ends.
  - `minContent` with `setMaxLines(n)` takes its floor from the first n words only.
- Left by batch 14's last review, in `PropertyGrid`, all rare and by reading only:
  - The "text" editor owes its commit only from `edited`: without the focus, a `selectionChanged` handler that
    refreshes the grid loses a screen reader's edit.
  - A combo row applies the text as typed before an app's `committed` handler tidies it.
  - While a screen reader sets the text of a focused editor, a handler that replaces the property set gets the
    text applied to the new objects, as with Enter.
