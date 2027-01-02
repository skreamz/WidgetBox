# Gap batch 14, text, forms and controls: design

Date: 2027-01-01. Status: waiting for approval. Second of five batches from the final gap audit
(`docs/superpowers/notes/2026-12-31-v1-final-gap-audit.md`), gaps 54 to 63 and 82 to 84.

## Intent

Settings screens, forms, chat boxes and logs need these in nearly every app. Today an app builds them
by hand or goes without. All of it is additive.

## Approaches

- **Settings on the widgets that exist (chosen).** One new widget, `WrapRow`, and no new concepts.
- **New widgets beside the old ones**, such as a CheckboxRow or a LogView. Two ways to do one thing.
- **Helpers in the guides only.** The examples would keep their workarounds, which the audit counted.

## Decisions

### 1. Checkbox, Radio and Switch text wraps (54)

- `setWrap(bool)`, off by default, as on `Label`. The box or track stays beside the first line.
- A tap anywhere on the text still toggles it.

### 2. Phone keyboard for TextEdit (55)

- `setInputKind`, `setCapitalization`, `setAutocorrect` and `setReturnKey`, as on `TextField`. A
  TextEdit has no password mode, so that kind is ignored.
- A `CodeEditor` turns autocorrect and capitals off on its TextEdit, unless the app has set them.
- **Enter sends:** `setEnterSubmits(true)` makes Enter emit `submitted` and Shift+Enter start a new
  line. Off by default. Without it a "Send" key would only add a line. SDL still can't show the
  key's label; the guide says so.

### 3. A finished edit (56)

- `TextField::committed` fires with the text on Enter, or once the focus has left, when the text
  differs from the last commit or `setText`. On Enter it comes before `submitted`.
- It is ComboBox's `committed`, moved up to TextField, so ComboBox code stays as it is. An open edit
  menu doesn't count as leaving the field. In a NumberField it fires for typed entries only;
  `editEnded` covers the rest.

### 4. Max length for screen readers (57)

- `AccessInfo::maxLength`. Android has a field for it. The other platforms have none, so there the
  description ends with "At most 12 characters" (a new text to translate).

### 5. NumberField suffix (58)

- `setSuffix("px")`, drawn at the end of the field in a new part, "suffix". It is not part of the
  text: it can't be selected, copied or typed over.
- Screen readers hear it in the description, because the value must stay the text that is edited.

### 6. Lines in a log (59)

- `TextEdit::appendLine(text)` starts a new line unless the document is empty, then does what
  `appendText` does: no undo step, the line limit, and staying at the bottom.

### 7. Slider (60)

- `editBegun` and `editEnded(committed)`, named as on NumberField. A drag is one edit, and so is each
  key press or screen reader step. An edit that loses the pointer ends as committed.
- **Escape during a drag puts the old value back** and ends with `editEnded(false)`. Today Escape goes
  on to the dialog around it.
- `setValueText(function)` gives the spoken value, such as "50 percent" or "Medium".

### 8. Dropdown type-ahead (61)

- Typing letters in the open list moves to the next match, by the rules lists already have.
- On a closed Dropdown it opens the list at the match. Enter chooses, so `changed` doesn't fire for
  every letter.

### 9. Disabling single entries (62)

- `Dropdown` and `ComboBox`: `setItemEnabled(index, on)` and `itemEnabled(index)`. `setItems` enables
  all again. `TabInfo::enabled`, true by default, for TabBar and TabView.
- `ListModel` and `TreeModel`: `virtual bool enabled(...)`, true by default. `StringListModel` and
  `TreeStore` get `setEnabled`. List, grid, tree and table views follow it.
- A disabled entry is drawn as disabled and told so to screen readers. The user can't select, activate,
  edit, drag or close it. Arrows, type-ahead, Shift ranges and Select All pass over it. Its tooltip works.
- App code may still select one, and one that is selected when it is disabled stays selected.
- A disabled tree item still opens and closes, and its children stay enabled.

### 10. A row that wraps (63)

- New `WrapRow`: children keep their own widths and start a new line when the line is full. For tags,
  filter chips and button rows; `FlowGrid` stays the one with equal columns.
- `setSpacing`, `setLineSpacing`, `setPadding` and `setMainAlign` (per line). `crossAlign` works within
  a line. A child with a stretch takes the room left in its line. A child wider than the row gets
  the row's width. It follows a right-to-left layout.

### 11. Whole Korean words (82)

- `Context::setKeepKoreanWords(bool)`, off by default. On, a line no longer breaks between two Korean
  letters, nor between one and a Latin letter or digit, only where a space or a sign allows it. A word
  longer than the line is still cut.
- It is one setting for the app, for labels, rich text and editors. Chinese and Japanese don't change.
- It travels in `TextOptions`, so a font provider that wraps another one passes it on by itself.

### 12. Shrink to fit (83)

- `setShrinkToFit(leastSize)` on `Label` and `Button`; 0, the default, is off. The size is a font size
  in layout units and grows with the user's text size.
- The widget asks for its full size as before. Only when it gets less room does the text shrink, in
  half-unit steps, until it fits or is at the least size. What still doesn't fit is then cut or
  wrapped as set.
- A wrapped text shrinks until its lines fit the height and no word is cut in two. In rich text all
  sizes shrink by the same factor.

### 13. Keeping a piece left to right (84)

- `wb::keepLeftToRight(text)` returns the text between two invisible marks, so "+2" or "3 - 1 = 2"
  reads the same inside an Arabic sentence. Each line of the text gets its own pair.
- The languages guide gets a section on it: when it is needed, with sums, scores and phone numbers,
  and when `setTextDirection` is enough.

## The examples

- The four logs (code_ide, editor_shell, scene_editor, game_ui's chat) use `appendLine`.
- scene_editor's text fields use `committed` in place of three signals and a shared flag.
- Nothing is added to an example just to show a feature.

## Not in this batch

- Type-ahead for letters outside A to Z and digits. Lists have the same limit. It goes to the
  "Not decided" list.
- Icons and separators in a Dropdown; section headers in lists; one shared size for several labels
  that shrink.

## Compatibility

For the release notes: Escape during a Slider drag restores the value; a field with a max length says so
to screen readers; letters typed on a focused Dropdown open it; a CodeEditor asks phones for no autocorrect.

## Testing

Unit tests for every rule above, each also in a right-to-left layout where sides matter. Fit and
wrapping tests run with the real font as well as the test font. Each platform's mapping of the max length
is tested as today. Real phone keyboards and screen readers go on the hardware checklist.
