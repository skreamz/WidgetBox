# TextEdit and TextDocument

WidgetBox has a general multi-line text editor, usable on its own for logs, consoles, notes and descriptions:

- `TextDocument` (`<widgetbox/text_document.hpp>`): the text, its changes and its undo history. It has no widget and no `Context`.
- `TextEdit` (`<widgetbox/text_edit.hpp>`): a view of a document. It keeps the selections, the layout and the find state, and has a find and replace bar (`TextFindBar`).
- Search (`<widgetbox/text_search.hpp>`): `SearchPattern`, `findAll` and `findNext`, for literal text and regular expressions, with or without a view.

All of it lives in `widgetbox::core`. The `widgetbox_editor_shell` example's Console (read-only, a log) and Notes (editable, with the find bar) panels are TextEdits. The theme parts (`TextEdit`, `TextFindBar`, `FindToggle`, `Label.find-error`) are in the [theming guide](theming.md), section 2. TextEdit also has the extension hooks a code editor is built from (sections 8 to 15): styled ranges, decorations, gutters, folding, anchored pop-ups with hover and the context menu, and input plug-ins; the editor shell's Notes panel shows line numbers, a bookmarks gutter, indentation folding and TODO marks, and its inspector's Description is the property grid's multi-line `"text"` editor ([inspector guide](inspector.md), section 5). Their theme classes are in the theming guide too.

```cpp
auto& notes = panel.add<wb::TextEdit>("first line\nsecond line");
notes.setWrapMode(wb::WrapMode::Viewport).setPlaceholder("Notes");
notes.onEdited([&] { markDirty(); });

auto& log = panel.add<wb::TextEdit>();
log.setReadOnly(true).setLineLimit(10000);
log.appendLine("Build started");
```

## 1. The document model

### Positions and lines

A `TextPosition` is a line index and a **byte column** in that line's UTF-8 (not a code-point or UTF-16 index). A `TextRange` is two positions; document calls accept either order and normalise to `start <= end`. A `TextSelection` is an anchor and a caret.

Lines are separated by `'\n'` only, and the last line has no line break after it. An empty document has one empty line, so `lineCount()` is at least 1. `lineText(i)` and `lineLength(i)` never include the `'\n'`.

Every position a document accepts is clamped (`clamp`): the line to the last line, the column to the line's length and then back to the start of the code point it falls inside. `offsetOf` and `positionOf` convert to and from byte offsets in the whole text. For language servers, `utf16Column(p)` counts UTF-16 code units before a position and `fromUtf16(line, units)` goes back (a unit inside a surrogate pair rounds down).

### Normalisation and line endings

Text is normalised on the way in, by `setText` and by every inserted text:

- `"\r\n"` and a lone `'\r'` become `'\n'`;
- each byte that does not start a valid UTF-8 sequence becomes U+FFFD;
- every other byte is kept, including NUL and the other control characters (a TextEdit keeps their bytes and draws nothing for them).

So the document always holds valid UTF-8 with `'\n'` line breaks. `setText` remembers how the text broke its first line: `lineEnding()` is `LineEnding::CrLf` when that was `"\r\n"`, else `LineEnding::Lf`. `textWithLineEndings()` writes every `'\n'` back as that ending, so a CRLF file saves as CRLF. `setLineEnding` changes it.

### Edits and change signals

`applyEdits(edits, options)` replaces a list of ranges, each with its (normalised) text, as one call:

- Ranges may touch but must not overlap. An overlap throws `std::invalid_argument` before anything changes.
- Changes are applied and emitted from the last range to the first, so each `TextChange::before` is valid in the document as it is at that emission.
- The call returns each inserted text's range in the final document, in the order given.
- A call made only of empty, no-op replacements changes nothing, emits nothing and records nothing.
- `replace(range, text)` is the one-range form.

Each change is announced twice:

1. `adjusting`: views map their selections (and their anchored data) here, so every `changed` handler sees every view consistent.
2. `changed`: host code (a highlighter, a dirty flag) uses this one.

A `TextChange` holds the replaced range before the change, the inserted range after it, views of the removed and inserted text (valid during the emission only), the document's new `revision()`, and `remaining`: how many changes the same `applyEdits`, `undo` or `redo` call emits after this one (0 on its last). A handler whose work is per line, not per change (a highlighter re-lexing a line that 500 carets edited), collects what the changes touch and does the work once at `remaining == 0`. `setText` emits `reset` instead (no `changed`). An edit, `setText`, `undo`, `redo` or `compact` from inside an `adjusting`, `changed` or `reset` handler throws `std::logic_error`. A handler may throw (the change is still applied and emitted; the first exception is rethrown at the end of the call) or destroy the document (the call stops touching it and returns an empty result).

### The piece table and its costs

The document is a piece table. Pieces point into two buffers: the original one (`setText`'s text) and an append-only add buffer. Each buffer has an index of its line starts. The pieces sit in a balanced tree (a treap with deterministic priorities), and each node counts its subtree's bytes and line breaks. Its costs:

- finding a line or an offset, and any edit: O(log pieces) plus the bytes touched;
- `text()`: O(bytes);
- typing at the end of the newest inserted text extends its piece instead of adding one, so typing adds no pieces;
- `setText` indexes its text in one pass (a million empty lines included).

After a load-and-edit burst a host may call `compact()`, which rewrites the text into one piece. It is never called implicitly. `pieceCount()`, `treeHeight()` and `lineIndexBytes()` are diagnostics for counted tests.

### Sharing a document

A TextEdit holds its document through a `std::shared_ptr`. `setDocument(doc)` shows another one (null makes a new empty one), and two views may show the same document. Each view keeps its own selections, scroll position and layout. They share the text and the undo history.

An edit in one view maps the selections of every other view through it:

- a position after the change moves with it;
- one inside a removed range goes to the removed range's start;
- a caret at the exact insertion point of a change made by code or by another view stays before the inserted text.

A view's own edits put its carets after the text they typed. `document().setText` (or `TextEdit::setText`) collapses every view's selections to {0, 0} and ends a drag or composition.

Multi-change edits made by code, or by another view sharing the document, update this view's selections change by change (each change costs a pass over the selections on its lines). This view's own edits map all their changes together, in one pass.

## 2. Undo

The undo history lives in the document, so views of one document share it. TextEdit does not use the host's `UndoStack`: it keeps its own history, as TextField does.

### Groups and merging

Each recorded `applyEdits` is a **group**. A group holds the inverse of its edits, the selections it began with (`selectionsBefore`, which undo restores) and the selections it ended with (`selectionsAfter`, which redo restores).

A call with `EditMerge::Typing` or `EditMerge::Deleting` joins the previous group when all of these hold:

- the previous group has the same merge kind;
- it has the same number of edits;
- nothing ended the run in between.

These end a run: `breakUndoMerge()`, undo, redo, `setUnmodified()`, an append, and the begin or end of an undo group. TextEdit calls `breakUndoMerge()` on every caret move, click, focus change and IME composition start.

`beginUndoGroup()` and `endUndoGroup()` join every recorded call between them into one group (nested pairs count as one); both end a typing run, so they suit host-level grouping, not wrapping each input event. `setUndoSelectionsAfter` replaces the newest group's selections after the fact.

A call with `EditMerge::Join` adds its edits to the newest group when `setUndoSelectionsAfter` could change that group (the latest edit was recorded into it and nothing came after), and leaves the group's typing run open: an input plug-in that closes a bracket after each typed `(` with a Join edit keeps the whole typing run one step. Otherwise (after an undo, redo, append, `setText` or `clearHistory`, or with an empty history) it starts a group of its own, as `Never` does. Inside an undo group the group's rule applies, and a Join edit first in the group makes the newest group the one the bracket joins.

In a TextEdit:

| Edit | Undo steps |
|---|---|
| A run of typed text | one step (`Typing`), ended by any caret move, click, focus change or other edit |
| An IME commit | a step of its own: typing just before and just after it are separate steps |
| A run of plain Backspaces, or of plain Deletes | one step (`Deleting`) |
| Enter, Tab, Shift+Tab, cut, paste, the word deletions (Primary+Backspace/Delete) | one step each; each ends a run |
| Typing or deleting at several carets | one step for all carets, which restores all of them |
| Replace | one step |
| Replace All | one step, however many matches |

Undo (Primary+Z) and redo (Primary+Shift+Z, Primary+Y) restore the selections the step began or ended with.

### Limits, clearing and appends

- `setUndoLimit(n)` keeps at most `n` groups (default `kUndoLimit`, 1000).
- `setUndoByteLimit(bytes)` limits the removed and inserted text the history holds (default `kUndoByteLimit`, 64 MiB). Past either limit the oldest groups are dropped, but never the newest one, even when it alone is larger.
- A new recorded edit clears the redo list.
- `setText` clears the history and marks the document unmodified. `clearHistory()` drops every group and leaves the text and `modified()` unchanged.

An edit with `recordUndo = false` is not recorded. Whether the history survives depends on the edit:

- **An end-append keeps it.** An unrecorded edit made only of insertions at the document's end changes no offset a recorded group points at, so the history is kept. It ends a typing run, and an unmodified mark can no longer be reached. `TextEdit::appendText` appends this way, so a log or console the user also edits keeps its undo.
- **Any other unrecorded edit clears it.** This includes `appendText` with `setLineLimit` trimming the oldest lines. Such an edit would shift the offsets the history holds, so the history is cleared rather than corrupted.

`modified()` is whether the history position differs from the one `setUnmodified()` marked. A mark that can no longer be reached counts as modified: it was dropped by a limit or with the redo list, or it came before an unrecorded edit. `modifiedChanged` fires when `modified()` flips, last, after the call that flipped it has finished.

## 3. Keys and gestures

Primary is Ctrl, or Cmd in Apple modifier mode (`Context::appleModifiers()`), without Alt, as in TextField. It is `Modifiers::primary`, which the Context fills on every key and pointer event it delivers, so a widget of your own can check `e.mods.primary` for the same rule. Keys act while the TextEdit is focused.

### Moving and selecting

| Keys | Action |
|---|---|
| Left, Right | one caret stop (a whole cluster), crossing line ends; with a selection and no Shift, collapse it to its start or end; in a line with right-to-left text the way they point (section 5, "Direction") |
| Primary+Left, Primary+Right | by word (TextField's word classes) |
| Up, Down | by visual row, keeping a sticky x per selection |
| Home | on a line's first row: the first non-blank, then column 0 on a second press; on a continuation row: the row's start |
| End | the row's end (at a wrap, before the spaces hanging at the break) |
| PageUp, PageDown | the text box's whole rows minus one |
| Primary+Home, Primary+End | the document's start and end |
| Shift with any of these | extends the selection |
| Primary+A | select all |

A caret at a wrapped row's break that End, Up/Down or a click past the row's end put there is drawn at the end of the earlier row. Typing there inserts before the break.

Every move by key reveals the primary caret.

Pointer gestures:

- **Mouse and pen.** A press puts the caret at the nearest stop of the row under it, and Shift+press extends. A drag selects, auto-scrolling near or past the viewport's edge. A double click selects a word and a triple click selects a line with its line break. Dragging after a double or triple click extends by words or lines.
- **Touch:** a pan scrolls, and a tap that did not pan puts the caret where it lifts. A long press (a touch hold) selects the word under the finger, with drag handles and the edit bar ([gestures guide](gestures.md), section 9). A `TextEdit` that cannot take focus (`focusable()` false, such as a read-only log) ignores the hold, so it cannot be selected by touch.

### Editing

| Keys | Action |
|---|---|
| typed text | replaces every selection |
| Backspace, Delete | the selection, else one caret stop (Backspace removes a whole cluster), joining lines at a line's ends; Primary: to the word's edge |
| Enter, Shift+Enter | inserts `"\n"` (with Ctrl, Cmd or Alt it is left to the host); after `setEnterSubmits(true)` plain Enter sends instead (below) |
| Tab | inserts the indent unit (`'\t'`, or `n` spaces after `setIndentUsingSpaces(true, n)`); with a selection spanning lines, indents every line the selections touch |
| Shift+Tab | removes a tab, or up to `indentWidth()` leading spaces, from each line the selections touch |
| Primary+C, Primary+X, Primary+V | copy, cut, paste (through the platform's clipboard; nothing without one) |
| Primary+Z; Primary+Shift+Z or Primary+Y | undo; redo |

**Getting out of a Tab-inserting editor.** Tab and Shift+Tab with Ctrl, Cmd or Alt are never consumed, so Primary+Tab (Ctrl+Tab) and Primary+Shift+Tab reach the window's focus navigation. `setTabMovesFocus(true)` leaves plain Tab and Shift+Tab to the window too, and read-only mode does the same.

**Keys left to the host:**

- Space is consumed only plain or with Shift, so Ctrl+Space, Cmd+Space and Alt+Space reach the host's key bindings (completion, for instance).
- A, C, V, X, Z and Y with Alt alone are not consumed, so menu mnemonics work.
- Gamepad input is not consumed.

**Copying with nothing selected.** Copy and cut join the selections with `'\n'`. An empty selection contributes its caret's whole line with its line break. Each caret line is taken once, and a selection inside or across that line is taken with it. Cut removes the same text: for the last line, that is the line and the line break before it.

**Paste:**

- **This view's own copy.** With as many pieces as selections, one piece goes to each. Otherwise, with as many runs of touching pieces as selections, one run goes to each, so a cut followed by a paste restores the text.
- **Whole lines.** A piece of whole lines (a copy with nothing selected) pasted at a caret goes above the caret's line, and the caret keeps its column. This holds for one caret as for many.
- **Other text.** When it has as many lines as there are selections, each selection gets one line. Otherwise the whole text goes to every selection.

The last line has no line break of its own. So when it is cut as a whole line, pasting it back above a caret lands one line off (VS Code behaves the same).

After every edit, selections that meet merge: two carets that Backspace brings together become one.

### Enter that sends, and the phone's keyboard

In a chat box Enter should send the message:

```cpp
auto& message = chat.add<wb::TextEdit>();
message.setEnterSubmits(true).setReturnKey(wb::ReturnKey::Send);
message.onSubmit([&] {
    send(message.text());
    message.setText("");
});
```

- Enter emits `submitted` and adds nothing. Shift+Enter starts a new line. Enter held down sends once.
- An input plug-in gets the key first, so the open completion list of a code editor keeps Enter. While an input method composes, Enter is its own.
- A read-only editor sends too, as it edits nothing.
- `submitted` comes last, after `edited`. The handler may clear the text or remove the editor.

On a phone `setInputKind`, `setCapitalization` and `setAutocorrect` pick the keyboard, as on a `TextField` ([editing widgets guide](editing-widgets.md#keyboard-kinds-and-enter)). There is no password mode: that kind is ignored. `setReturnKey` only asks for a label on the Return key, and SDL3 can't show it ([mobile guide](mobile.md), section 7). Without `setEnterSubmits` a key that says "Send" would only start a new line.

### Multiple cursors and column selection

| Gesture | Action |
|---|---|
| Alt+click | adds a caret (it becomes the primary); on one of several existing carets, removes it |
| Alt+double click, Alt+triple click | adds a word or a line |
| Alt+drag | adds a selection |
| Alt+Shift+drag, or a drag with the middle button | a column selection, replacing the others |
| Shift+Alt+Up, Shift+Alt+Down | adds a caret on the row above the topmost caret, or below the bottommost one, at its sticky x |
| Primary+D (`addNextOccurrence()`) | with an empty primary selection, selects the word at the caret; otherwise adds the next occurrence of the primary selection's text, wrapping, skipping ones already selected |
| Escape | first closes an open find bar, else keeps only the primary selection; otherwise it bubbles |

A column selection makes one selection per visual row between the press and the pointer, from the press's x to the pointer's x on that row. It works by x, so proportional fonts work. A row that ends before the press's x gets a caret at its end. The selections of a wrapped line's rows touch at each wrap, so they merge into one: a column across a wrapped line gives fewer selections than rows.

Primary+D searches case-sensitively. It matches whole words only while the selections are the ones a word selection by Primary+D started.

Every edit applies at every selection as one `applyEdits`: one undo step that restores every caret. Each selection keeps its own sticky x and its own side of a row break.

### IME composition

Composition follows TextField's rules at the primary selection:

- The preedit is drawn inline, underlined, in place of the primary selection. The other selections show nothing until the commit, which is typed at every selection as an undo step of its own.
- While composing, the input method owns the keys. Every key-down is consumed without effect except Tab, Escape, Back, PageUp and PageDown, which bubble.
- Blur, a press, `setSelections`, `setDocument`, `setText`, and a document change touching the lines of the primary selection abandon the composition. The platform is told through `PlatformBackend::clearComposition`.
- A change elsewhere, such as a line appended to a log, only moves the composition. An editable console that receives output stays usable with CJK input methods.
- `textInputArea()` is the primary caret's row, with the caret's x inside the preedit.

## 4. Read-only mode, logs and consoles

`setReadOnly(true)`:

- **Still works:** moving the caret, selecting, copying, find (without the replace row) and scrolling.
- **Refused:** typing, cut, paste, undo, redo, Backspace, Delete, Enter and Tab. Their keys bubble, and so does every letter key without Primary.
- **Edits by code** (`appendText`, the document's own calls) still apply.
- `acceptsTextInput()` is false, so phones show no on-screen keyboard.

For logs and consoles:

- `appendText(text)` inserts at the document's end without recording an undo step. The history is kept (section 2). A caret at the end stays before the new text. When the view was scrolled to the bottom before the append, it stays at the bottom, following the tail. Otherwise the view stays where the user scrolled.
- `appendLine(text)` does the same with the text on a line of its own. It starts a new line first, unless the document is empty, so a log has no empty line at its top or bottom.
- `setLineLimit(n)` (0, the default: none) removes the oldest lines past `n` in the same edit as the append that passes it. That edit is not only an end-append, so it clears the undo history. The view keeps the user's place while trimming (section 5, scroll anchoring).
- `edited` is never emitted for `appendText`, `appendLine`, `setText` or edits made through the document. It is emitted only for the user's edits, and for `cut`, `paste`, `undo`, `redo`, `replaceCurrent` and `replaceAll`.

A console that adds one message per line, with the newest last:

```cpp
console.appendLine("Compiling 12 files");
console.appendLine("Done");
```

With nothing selected, Primary+C copies the caret's line and its line break, so after Primary+End it copies the newest message.

## 5. Layout, wrapping and scrolling

### Lines, chunks and tabs

A TextEdit has no child widget per line. Only the rows in the viewport are laid out and painted, and at most `kLayoutCacheLines` (1024) laid-out lines are kept (the least recently painted are dropped).

Each line is laid out as **chunks**:

- A chunk is at most `kChunkBytes` (2048) bytes. It is cut after the last space within the final 256 bytes of a full chunk; otherwise at a cluster boundary chosen from the bytes around it, so the cuts move with the text even in a line without spaces.
- Every tab is a chunk of its own, never shaped. It advances to the next multiple of `tabWidth()` space advances after the pen, measured from the start of the row. `setTabWidth(columns)` takes 1 to 16 (default 4).
- Each chunk has its own `FontProvider::caretStops`, and is shaped only when first painted, so painted glyphs and caret stops always agree.
- Shaping and kerning restart at every chunk, tab and row edge (accepted: only lines longer than 2048 bytes, tabs and wrapped rows show it).
- A font, scale, theme or tab-width change drops every layout.

**Direction.** A line with Hebrew or Arabic letters or a direction mark in it is a *mixed line*. Each of its rows is put in reading order by Unicode's rules (UAX #9), as a `Label`'s lines are. The line's first letter that has a direction gives the line its own, or `setTextDirection` gives one to every line: `LeftToRight` suits code and logs. In a mixed line:

- Every row starts at the same edge of the text box, whichever way its text reads: the left one, or the right one in a right-to-left layout ([languages guide](languages.md#9-right-to-left-layout)). Blanks that hang at the end of a right-to-left row stand on its left.
- Positions, selections, Home, End, Backspace, Delete and every edit go by the order of the text. Left and Right go the way they point, and past a row's edge into the row before or after.
- Where the direction changes, one position has two places on the screen. The caret stands at the one beside the text it came from. `rectAt(p)` and `rectAt(p, true)` give the two.
- A selection, a match, a decoration or a span's background over such a place is one box for each part.

Its limits:

- Arabic letters join only within a chunk. They do not join across a direction mark, or where a very long line without spaces is cut.
- A very long mixed line types slower, because each key puts the whole line in order again: 10 to 20 ms in a line of 300 KB on a desktop computer, where a left-to-right line takes about 1 ms. A line that is not mixed costs nothing extra.

**Direction marks.** Unicode has twelve invisible marks that change the order text is shown in (U+061C, 200E, 200F, 202A to 202E, 2066 to 2069). A TextEdit obeys them, as prose needs. `setDirectionMarksShown(true)` shows each as a small box with its code ("202E") instead, and does not obey it: the line then reads as its bytes do, except that right-to-left letters still read right to left among themselves. A shown mark is a chunk of its own and one character to the caret, the selection, search and edits; the text itself does not change. `CodeEditor` turns this on, because hidden marks have been used to make code read differently from what it does ("Trojan Source"). The box is the theme part `direction-mark`.

The caret moves by caret stops, so it never lands inside a cluster or a code point. Backspace removes a whole cluster.

### Wrapping and its break rules

`setWrapMode(wb::WrapMode::Off)` (the default) scrolls horizontally. While wrapping is off the content is as wide as the widest line laid out so far, so it grows as lines are seen. `WrapMode::Viewport` breaks each line into rows as wide as the text box and scrolls vertically only.

Rows break, from each chunk's caret stops, by Unicode's line-breaking rules (UAX #14), as the lines of a `Label` do:

- after a run of spaces or tabs, which hang past the edge rather than start a row;
- after a hyphen inside a word, after a slash, and before and after an em dash;
- before and after ideographs, kana and Hangul syllables (`Context::setKeepKoreanWords` keeps Korean words whole);
- never before closing brackets and punctuation (`) ] } , . ; : ! ?` and their CJK forms), nor after opening brackets, nor inside a number such as `1,234.50`;
- in Thai, Lao, Khmer and Burmese where the app's word breaker says ([languages guide](languages.md#where-lines-break)), else between any two characters;
- a piece wider than the row breaks before the first character that does not fit.

Every row holds at least one character and every line at least one row. Continuation rows start at x 0, and a tab there aligns to the row's start.

After a width, font or wrap-mode change, every line's row count is first an estimate: `ceil(bytes * 0.6 * fontSize / width)`. The scrollbar is right on average at once. The visible lines are measured exactly at each layout, and the rest are measured `kWrapBatchLines` (512) per update, by caret stops only, until none is estimated.

### Scroll anchoring

Row counts can change above the first visible row: an estimate refined, a width change, an edit above the view, or `appendText` trimming the oldest lines. Whenever they do, the next layout keeps the first partly visible row's text at the same y, with wrapping on or off. An insert exactly at that row's start pushes the top line down. `setScrollOffset`, a reveal and following the tail take precedence over anchoring, but a scroll by input made in between is kept.

The caret stays visible after every edit by input. `revealPosition(p)` scrolls the least amount that shows a position, at the next layout. `revealPosition(p, wb::RevealAlign::Center)` puts the position's line in the middle of the view instead (`Start` at the top, `End` at the bottom), clamped at the ends of the document, which suits opening a file at a line. A reveal asked for before the editor has a height (just created, not laid out yet) waits for the first layout that gives it one; a user scroll, an explicit `setScrollOffset` or another reveal drops it, while following the tail on `appendText` keeps it. The [layout guide](layout.md#revealing) has the same rules for lists and scroll areas. `positionAt(windowPoint)` and `rectAt(position)` convert between window points and positions; `rectAt` is nullopt for a row outside the laid-out viewport.

### What edits cost

Typing in a 10 000-line file costs a bounded amount of work per keystroke, independent of the file's length: the counted tests in `tests/core/test_text_edit_perf.cpp` assert it. The known costs that grow:

- **Long lines without spaces.** An edit in such a line re-measures chunks in proportion to the edit's size. A one-character edit re-measures 1 or 2 chunks. A 1000-byte paste into a 1 MB base64 line re-measures about 230.
- **Reading the rest of the line.** An edit re-reads and hashes its line from the edit to the line's end, which is O(bytes).
- **Opening a wrapped document.** It reads every line's length once. Afterwards the view keeps the lengths, so a width change asks the document for none of them.
- **Edits by code or another view.** Multi-change edits made this way update this view's selections change by change (section 1).

Appending to a capped log (`appendText` with `setLineLimit`) costs the lines appended and trimmed, not the lines kept: the per-line tables drop their oldest entries without moving the others, and the row map's prefix sums are extended and trimmed in place. The counted test "appending to a capped log costs the same at 10k and 100k lines" asserts it. (With the find bar open, each append still shifts every match's line: O(matches).)

## 6. Search

### Literal search

`SearchOptions{caseSensitive, wholeWord, regex}`:

- **Literal patterns** match bytes.
- **Case-insensitive search** folds ASCII letters only: non-ASCII text matches exactly.
- **Whole word** means neither edge of a match lies inside a word, that is, between two word characters (TextField's word class 1). So a needle may begin or end with punctuation: `-foo` is found in `a -foo b`, and `foo` is not found in `foobar`.
- **Invalid UTF-8 in a pattern** has each bad byte replaced by U+FFFD, as the document does.

### Regular expressions

Regular expressions run on WidgetBox's own engine, a Pike VM. It costs time linear in the line's length times the program's size, never backtracks and never recurses on the input. `std::regex` is not used, because it backtracks exponentially, recurses on the input (overflowing the stack on long lines), and differs between standard libraries.

The syntax covers one line; nothing matches a line break.

| Syntax | Meaning |
|---|---|
| `.` | any code point |
| `[...]`, `[^...]` | a class or its complement, with ranges and the escapes below |
| `\d \D` | ASCII digits, and not |
| `\w \W` | word characters (TextField's word class 1), and not |
| `\s \S` | spaces and tabs, and not |
| `\b \B` | a word boundary, and not |
| `^ $` | the line's start and end |
| `( )` | a capture group; groups 1-9 capture, later groups do not |
| `(?: )` | a non-capturing group |
| `\|` | alternation, leftmost-first (as in Perl and JavaScript) |
| `* + ? {n} {n,} {n,m}` | repeats, lazy with a trailing `?` |
| `\\ \t \xHH \u{H...}` and any escaped ASCII punctuation | escapes |

Any other character after `\` is "Invalid escape". A `{` that does not start a counted repeat is a literal.

Errors name the byte offset in the pattern, for example "Unbalanced parenthesis at 0". A pattern is refused, with its message, when:

- a repeat count is over `kMaxRepeat` (1000): "Repeat count too large";
- groups and repeats nest deeper than `kMaxNesting` (100): "Pattern nested too deeply";
- the program needs more than `kMaxProgram` (4000) instructions with counted repeats expanded: "Pattern too complex".

**Empty matches are never results.** A search returns the leftmost non-empty match, so `^`, `$` and `a*` alone find nothing, and `a*?` on `aaa` finds `a`. Replace All never inserts at every position.

**Repeats of a body that can match nothing:**

- An iteration of `*`, `+` or `{n,}` that matches nothing ends that loop (as in JavaScript).
- The copies of a counted repeat, and `?`, accept an empty body (as in Perl).
- Quantifiers may be stacked, and each applies to the one before: `a*+` means `(?:a*)+` (not possessive), and `a{2}{3}` means `(?:a{2}){3}`.

**Replacement.** With a regex, `$0`-`$9` and `$&` insert groups (a group that did not take part inserts nothing), `$$` inserts a dollar, and any other `$` is kept. A literal replacement is inserted as is.

### Budgets and searching a document

Every search counts **steps**. A regex step is one VM instruction: a thread advanced over a code point, or a jump, split, save or assertion, so zero-width work is bounded too. A literal search counts a step per byte examined. `findAll` also counts a step per line visited.

- `findAll(doc, pattern, FindAllOptions)` returns the matches of a line range in document order, without overlaps. It stops with `complete == false` at `limit` matches (default `SearchPattern::kMaxMatches`, 20 000) or after `budget` steps (default `SearchPattern::kStepBudget`, 20 000 000).
- **Continuing a search.** After a stop, `{nextLine, nextColumn}` is where a continuing search starts. To continue inside a line, pass the result's `state` back as `resume`. A chain of small budgets continued from `nextColumn` alone can stall: `[ab]+c` over a long run of a's keeps column 0 until the run ends. With the state, every call makes progress. A state is used only with the same document (`TextDocument::id()`), the same pattern, and a line whose text has not changed. After edits elsewhere, "not changed" is checked by the line's length and a 64-bit hash saved with the state: the state depends only on the line's text, so any line with that text may continue it (a hash collision could only give wrong matches on that line). Hashing counts one step per 64 bytes: a state saved for a line hashes it once, later slices of the unchanged line carry the hash, and checking a state after edits hashes the line again.
- `findNext(doc, pattern, from, forward, wrapAround, budget)` finds the next or previous match, wrapping. It returns nothing when the budget runs out.

Limits:

- one line per match: there are no multi-line patterns;
- no search in a selection;
- ASCII case folding only;
- when a slice's budget is below a line's hash cost (a continued state hashes its line at one step per 64 bytes), the search advances one position per call: the find bar's 1 000 000-step slice reaches this only on a single line above about 64 MB.

## 7. The find bar

`openFind(withReplace)` (Primary+F; Primary+H with the replace row) creates the bar on first use, over the viewport's top-right corner (top left in a right-to-left layout). If the primary selection is non-empty, on one line and at most 1000 bytes, it becomes the find text (escaped when the regex toggle is on). The find field is focused with its text selected.

The bar:

- The first row holds the find field (on a phone it asks for a search keyboard, `TextInputKind::Search`; the replace field keeps a text keyboard), the toggles "Aa" (match case), "W" (whole word) and ".*" (regular expression), and the close button.
- The status shows "3 of 120", "120 results", "No results", or "120+ results" while the search is incomplete or stopped at `SearchPattern::kMaxMatches`. A match Next found past that limit shows "? of 20000+". An invalid pattern shows its error message, tagged `find-error`.
- Previous and Next sit at the end of the first row when they fit, else on a row of their own.
- The replace row (the replace field, Replace and Replace All) shows after Primary+H and never in read-only mode.

Keys while the bar has focus:

| Keys | Action |
|---|---|
| Enter / Shift+Enter in the find field | next / previous match |
| Enter in the replace field | replace the current match, then find the next |
| Primary+Alt+Enter | Replace All |
| F3 / Shift+F3 (anywhere in the TextEdit) | next / previous match |
| Alt+C, Alt+W, Alt+R | flip match case, whole word, regular expression |
| Primary+F | focus the find field, selecting its text |
| Primary+H | show the replace row and focus it |
| Escape | close the bar; focus returns to the TextEdit |

**When the matches are searched:**

- Editing the find text searches `kFindDebounceSeconds` (0.15 s) after the last keystroke. A toggle searches at once.
- Matches are found in slices of at most `kFindFrameSteps` (1 000 000) steps, one slice per update, the visible lines first, until every line is searched or `SearchPattern::kMaxMatches` are found. A long line continues inside itself in the next slice, so no frame does more than one slice of work.
- After an edit, only the changed lines are searched again. The matches after them shift with the line delta, and one edit's changes are applied to the matches together.

**Highlights.** Every match in view is painted in the `find-match` part's background, and the current match (the one the primary selection covers exactly) in `find-current`'s.

**From code:**

- `setSearch(pattern, options)` searches and highlights with or without the bar.
- `searchMatches()`, `searchComplete()` and `currentMatch()` read the results.
- `findNext()` and `findPrevious()` select and reveal a match.
- `replaceCurrent(r)` replaces the current match when the primary selection is exactly it, then finds the next.
- `replaceAll(r)` replaces every match in one undo step and returns the count. It has no match limit but stops at `SearchPattern::kStepBudget`: what was found is replaced, and the bar says "Replaced N (search stopped early)".
- `closeFind()` hides the bar and the highlights and keeps the pattern for F3 and the next `openFind`.

## 8. Extension hooks: the common rules

TextEdit has the hooks a code editor builds on: styled ranges, decorations, gutters, folding, anchored pop-ups with hover and the context menu, and input plug-ins. Their types are in `<widgetbox/text_edit_hooks.hpp>`, which `text_edit.hpp` includes. The `widgetbox::code` module is built from these public hooks alone, apart from the phone keyboard's defaults; a contract test (`tests/core/test_text_code_contract.cpp`) proves that (section 15).

Four rules hold for every hook:

- **Push, not pull.** The host pushes data into the TextEdit: spans per line, decorations per layer, markers per gutter column, fold regions. The TextEdit stores it, moves it through every document change and paints it. No host code runs in `measure`, `arrange` or `paint`. Host code runs only from input handlers, `afterLayout()` (the signals) and the plug-in hooks.
- **Mapped before `changed`.** Pushed data is moved in the document's `adjusting` signal, so every `changed` handler already sees it at its new place. A host re-pushes from `changed`, a timer or a signal, never from layout.
- **Themed by class.** A span, a decoration and a gutter marker name a class. Its look is the theme's rule for a virtual type: `TextSpan.<class>`, `TextDecoration.<class>` or `GutterMarker.<class>` (the [theming guide](theming.md), section 2). Theme files restyle syntax colours and diagnostics with the rest of the UI.
- **Cleared on reset.** The document's reset (`setText`) and `setDocument` drop every span, decoration, marker and fold region. Classes, layers, priorities, gutter columns and style overrides are kept.

Bad data never crashes. Each hook clamps, sorts or drops what it is given, and the sections below say which.

What mapping costs: a change that keeps the line count (a keystroke) visits only the data on or around its own lines. A change that adds or removes lines also visits every later decoration, marker and fold region (O(items after it)); spans on later lines move with their lines for free. The counters `spansMapped`, `decorationsMapped`, `markersMapped` and `foldsMapped` (section 16) count these visits.

## 9. Styled ranges

A span colours part of one line: `TextSpan{begin, end, cls}`, byte columns `[begin, end)` and a class id.

```cpp
const std::uint16_t keyword = edit.spanClass("keyword");  // interned: the same id for the same name
const wb::SpanLayerId lexer = edit.spanLayer("lexer");     // priority 0
const wb::TextSpan spans[] = {{0, 6, keyword}};
edit.setLineSpans(lexer, 3, spans);                          // replaces line 3's spans in the layer
edit.setSpanStyle("keyword", wb::TextSpanStyle{.foreground = wb::Color{0x56, 0x9C, 0xD6, 0xFF}});
```

**Data model.**

- `spanClass(name)` interns a class name. Id 0 is "no class" and paints nothing. At most 65 535 classes per TextEdit; past that it throws `std::length_error`.
- `spanLayer(name, priority)` creates a layer, or finds it and sets its priority. Layer ids are never reused. `SpanLayerId` is an opaque `enum class`; `SpanLayerId::Invalid` (also the value-initialised id) names no layer. At most 65 535 layers.
- `setLineSpans(layer, line, spans)` replaces a line's spans in a layer. Spans are clamped to the line and snapped outward to code-point boundaries. Empty spans, class 0 and unknown classes are dropped, and the rest are sorted by start (stably). An unknown layer, or a line past the document, does nothing.
- `clearSpans(layer, first, last)` drops a layer's spans on the half-open line range `[first, last)`, the same form as `visibleLines()`. `lineSpans(layer, line)` reads them back as stored and mapped.
- A line keeps at most `TextEdit::kMaxSpansPerLine` (65 535) spans per layer: `setLineSpans` keeps the first ones after sorting, and a line join keeps the first ones in line order.

**Storage.** Each layer keeps an 8-byte slot per line pointing into one pool of spans (12 bytes each) for the whole layer. A line's spans take a block of the pool sized to a capacity class (1, 2, 3, 4, 6, 8, 12, 16, then 1.5 times larger up to 65 535). Pushing spans that still fit the line's block reuses it, so a highlighter re-pushing a line allocates nothing; freed blocks are reused by lines of the same class. The pool grows by an eighth at a time, and it is compacted in one pass when more than half of it is unused (and the unused part is at least one span per 8 lines, so the pass is paid for by what was freed), and released when the layer holds no spans. A freshly highlighted layer of 10 000 lines at 5 spans a line costs at most 90 bytes a line, and at one span at most 26. Edits add slack: an edit that adds lines opens a gap in the per-line slots of about half their count (one line inserted into that 5-span layer brings it to about 93 bytes a line), and freed blocks wait for reuse until the next compaction. `lineSpans` points into the pool, so the span it returns is valid only until the layer's spans or the document next change. `spanMemoryBytes()` reports the bytes the layers hold (the pools' capacity plus the per-line slots), a diagnostic like `TextDocument::lineIndexBytes()`.

**Overlaps.** Each field (foreground, background, font family) is resolved on its own. Across layers the higher priority wins (ties: the later-created layer). Within a layer the later span in `lineSpans` order wins. So a semantic-token layer above a lexer layer can set only a foreground and keep the lexer's background.

**Look.** A class resolves as `theme().resolve("TextSpan", cls, {})`. A field equal to the same field of the class-less `resolve("TextSpan", "", {})` counts as unset, so the TextEdit's own colour applies. The fields read are `foreground`, `background`, `fontFamily`, `fontWeight` and `fontItalic` (`TextSpan.keyword { font-weight: bold }`, `TextSpan.comment { font-style: italic }`); a weight or slant the family lacks is synthesised, as for any text. A synthesised bold widens the advances, so in monospaced code prefer a family with a real bold face; a synthesised italic keeps them. Where spans overlap, the family, weight and italic merge field by field like the colours, so an italic `comment` span over a bold `keyword` span is bold italic (a field equal to the class-less rule's still counts as unset, so a span cannot set the weight back to 400 over a bold one). A span's face splits the line's chunks, so carets and wrapping follow it. There are no per-span font sizes. `setSpanStyle(cls, style)` overrides the theme field by field in code; `std::nullopt` removes the override. While the TextEdit is disabled, span foregrounds are ignored.

**Painting.** Span backgrounds are filled after the current line and before the find matches. Glyphs are coloured one by one, by their cluster's first byte, through `Painter::glyphRun` with per-glyph colours. A span whose font family differs splits the line's chunks there: the chunk is measured and shaped in that family, and an edge inside a grapheme cluster moves to the cluster's end. A span that changes only colours repaints without laying the line out again. The line being composed by an IME is painted without spans.

**Mapping.**

- Inserted lines get no spans, and removed lines lose theirs.
- On a change's lines, a span after the change moves with its text, a span overlapping a removed range shrinks, and a span containing an insertion grows with it.
- An insertion at a span's start moves the span; one at its end leaves it as it is. So a keyword's colour never bleeds into the text typed after it.
- Enter inside a span cuts it in two, one part on each line; the inserted text belongs to neither.
- When lines are joined, the tail that moves up keeps its spans, shifted.

The host re-lexes afterwards and pushes the right spans (section 15).

**Lazy producers.** `visibleLines()` is the half-open range of lines with a laid-out row in view, `{0, 0}` before the first layout. `visibleLinesChanged(first, last)` is emitted from `afterLayout()` when that range changes, and once after the document's reset or `setDocument`. A highlighter lexes the shown lines first and the rest in idle slices. `spanGeneration()` changes whenever the TextEdit drops every span at once: on the document's reset and on `setDocument` with another document, even one shown before (A, then B, then A again in one event). Edits, `setLineSpans` and `clearSpans` never change it. `setDocument` emits nothing, so a producer records the value when it starts and starts over when it differs.

## 10. Decorations

A decoration marks a document range, possibly across lines: `TextDecoration{range, cls, kind, tooltip}`.

```cpp
const wb::DecorationLayerId lsp = edit.decorationLayer("diagnostics", 10);
edit.setDecorations(lsp, {
    {{{4, 8}, {4, 13}}, "error", wb::DecorationKind::Squiggle, "undefined name 'vaule'"},
    {{{9, 0}, {9, 0}}, "warning", wb::DecorationKind::Squiggle, "unused variable"},  // empty: drawn 4 units wide
});
```

**Data model.**

- `decorationLayer(name, priority)` creates a layer or sets its priority. At most 65 535 layers. `DecorationLayerId` is an opaque `enum class`; `DecorationLayerId::Invalid` (also the value-initialised id) names no layer, so a member that defaults to it is safe to pass before the layer exists.
- `setDecorations(layer, list)` replaces the layer's decorations. Ranges are normalised: reversed ends are swapped, each end is clamped to the document (a line past the last goes to its end), the start moves back and the end forward to code-point boundaries. A layer is kept sorted by start.
- `decorations(layer)` reads a layer as stored and mapped. `decorationsAt(p)` answers every layer's decorations at `p` (start <= p < end, plus the empty ones at p), highest priority first.

**Kinds and look.** A class resolves as `theme().resolve("TextDecoration", cls, {})`. A class with no rule gets the theme's defaults: the text colour, the border colour and no background.

| Kind | Draws | Style fields |
|---|---|---|
| `Highlight` | fills the range | `background` |
| `Underline` | a 1-unit line (at least 1 px) at the row's bottom | `foreground` |
| `Squiggle` | a zigzag of period 4 and amplitude 1.5 units at the row's bottom, 1 unit wide | `foreground` |
| `Strike` | a 1-unit line at mid-height | `foreground` |
| `Box` | an outline around each row's part | `border`, `borderWidth` (at least 1 unit), `radius` |

A decoration across lines draws on every shown row of its range. Highlight, Box and Underline also cover each line break the range continues past, as the selection does, so blank lines inside the range show it. An empty range draws over the cluster at its position, or 4 units wide at a line's end (LSP diagnostics are often empty). Decorations keep painting while the TextEdit is disabled: diagnostics are information, and the state does not restyle them. Only decorations meeting a row's columns in view are painted.

Paint order per row: the current line, Highlight decorations (by layer priority, low first), span backgrounds, find matches, the selection, glyphs, then Box, Underline, Squiggle and Strike decorations (each kind by layer priority, low first), and the carets.

**Mapping.** Both ends move with the text. An insertion exactly at either end stays outside, so a decoration never grows from its edges (an empty one stays before the inserted text); an insertion inside grows it. Deleting the whole range leaves an empty decoration at the cut, kept until the host replaces it. Undo brings the text back but not the old range: the host re-pushes. A keystroke visits only that line's decorations, plus the few that span lines and start before it (kept apart); a change that adds or removes lines also visits every later one.

**Tooltips.** `tooltipAt` over a decorated cluster answers the non-empty tooltips of `decorationsAt` there, joined by `"\n"`, anchored at the cluster's rect (or its 4-unit box at a line's end). Elsewhere it does not answer, so the TextEdit's own tooltip applies. A decoration tooltip that is pending or shown hides when `setDecorations`, a document change or a reset may have changed it; the next pointer move asks again. The line being composed by an IME has no decoration tooltips.

## 11. Gutters

The gutter is a strip between the padding and the text box, on the side where the layout starts (the left, or the right in a right-to-left layout), `gutterWidth()` wide. It scrolls vertically with the text and never horizontally. Its columns, from that side by order (ties in the order added, the built-in ones first):

1. the host's marker columns (`addGutter(id, width, order)`, default order -100);
2. the line numbers (order 0, while `setLineNumbers(true)`; off by default);
3. the folding column (order 100, one line height wide, shown while there are fold regions and `setFoldMarkers(true)`, the default).

```cpp
edit.setLineNumbers(true).addGutter("breakpoints", 14);
edit.onGutterPressed([&](std::string_view column, std::size_t line, const wb::PointerEvent& e) {
    if (column != "breakpoints" || e.button != 0) return;
    const bool on = edit.gutterMarker(column, line) != nullptr;
    edit.setGutterMarker(column, line, on ? std::nullopt
                                          : std::optional(wb::GutterMarker{.cls = "breakpoint"}));
});
```

**Line numbers.** The column is as wide as the digits of the line count (at least 2) times the advance of `"0"`, plus the `gutter` part's left and right padding. Each line's 1-based number is drawn on its first row only, against the text's side of the column (right-aligned, or left-aligned in a right-to-left layout, where the gutter is at the right), in the `line-number` part's foreground, or `line-number-current`'s for a line holding a caret.

**Markers.** `setGutterMarker(column, line, marker)` sets or (with `std::nullopt`) removes a line's marker; one per line and column. `GutterMarker{cls, icon, text, tooltip}` is drawn centred in its line's first row: the icon (scaled down to fit, and tinted with `resolve("GutterMarker", cls, {}).foreground` when monochrome), else the text in that foreground, else a filled circle 0.6 of the smaller of the column's width and the line height. A non-empty tooltip answers `tooltipAt` over the cell. `clearGutterMarkers(column)` empties a column, `removeGutter(id)` removes it and returns whether it existed.

Edge cases: `addGutter` throws `std::invalid_argument` for an id already added, `"line-numbers"` or `"folding"`. A width that is not a finite positive number is 0. `setGutterMarker`, `clearGutterMarkers` and `gutterMarker` do nothing (or return null) for an unknown column; a marker past the last line is ignored.

**Mapping.** Markers on a change's removed lines are dropped, except that the change's first line keeps its own marker, or takes the last line's when it has none. So joining two lines keeps the first line's marker, else the second's: Enter then Backspace round-trips. Inserted lines have no markers. Enter at a marked line's start (column 0, nothing removed) moves its marker down with the text, as an IDE's breakpoint does; a split elsewhere leaves it on the first line.

**Pointer.** A mouse or pen press (any button) on a row of a column, or a touch tap there, emits `gutterPressed(column, line, event)`. The ids of the built-in columns are `"line-numbers"` and `"folding"`. A primary-button press on the line numbers first selects that line with its line break; Shift extends by whole lines, and a drag extends by lines. Presses in the other columns leave the selections alone. `gutterPressed` comes after `selectionChanged` and `foldsChanged`, and is still emitted when one of their handlers throws. A right click in the gutter opens no menu: the host opens its own from `gutterPressed` (a breakpoint menu). The cursor over the gutter is the arrow.

The theme parts: `gutter` (the strip's background and the line numbers' padding), `line-number`, `line-number-current`, `fold-marker` (the arrows) and `fold` (the box after a folded line).

## 12. Folding

A `FoldRegion{startLine, endLine}` keeps its start line shown and hides lines `startLine + 1` through `endLine` while folded.

```cpp
edit.setFoldRegions(wb::indentFoldRegions(edit.document(), edit.tabWidth()));
edit.fold(12);
edit.onFoldsChanged([&] { saveFoldState(); });
```

**Data model.** `setFoldRegions` sorts the regions by start line and drops: a region with `endLine <= startLine` or past the last line, a second region on a start line (the outermost is kept), and a region crossing an earlier kept one. Kept regions nest or are disjoint. A new region starting on a folded region's line stays folded. The calls: `foldRegions()`, `fold`, `unfold`, `toggleFold` (each returns whether something changed), `foldAll`, `unfoldAll`, `isFolded(startLine)`, `isLineHidden(line)`.

`indentFoldRegions(doc, tabWidth)` builds regions by indentation: a non-blank line followed by deeper lines starts a region ending at the last deeper line. Blank lines between them belong to the region; trailing blank lines do not. A tab counts `tabWidth` columns. It is O(lines). A host re-runs it after edits (the editor shell does so 0.3 s after the last edit, on a Context timer).

**Hidden lines** have no rows. Painting, Up and Down, PageUp and PageDown, clicks and every row geometry skip them, and Left and Right step over them. A folded start line is followed, one space advance after its text, by a box showing U+2026 (the `fold` part: background, radius, padding, foreground). A press on the box unfolds the region. The box counts in the content width (wrapping off), and a folded line wraps that much short of the edge (wrapping on).

**Input.** The folding column shows an arrow on each region's start line (the `fold-marker` part's foreground), down while unfolded and to the text while folded (right, or left in a right-to-left layout); a primary press or a touch tap toggles it. Primary+Shift+`[` folds the innermost region holding the primary caret's line; Primary+Shift+`]` unfolds it. Copying a selection across a folded region copies the hidden text too.

**What unfolds.** A selection placed or extended into a hidden line, by code, the find bar, undo, Primary+D or a drag, unfolds every region hiding it. So:

- Primary+A unfolds a region that runs to the document's last line (the selection's end is in it).
- Backspace, Delete or Primary+End reaching into a fold unfold it.
- Folding moves selection ends it would hide to the end of the outermost folded start line.

**Mapping.** Regions move with inserted and removed lines; lines inserted at a start line's column 0 move the region down. A region whose start line is removed is dropped. That includes joining the start line onto the line above it (Backspace at its column 0), and removing it whole with its line break, as a line limit's trim does; Enter then Backspace round-trips. A region whose hidden lines, or whose start line's line break, an edit touches unfolds. A region left with `endLine <= startLine` is dropped.

**Signals.** `foldsChanged` is emitted after input that folded or unfolded (the arrows, the box, the keys), and from `afterLayout()` when a selection or an edit unfolded a region. Fold calls by code emit nothing.

## 13. Anchored pop-ups, hover and the context menu

**Pop-ups.** `openPopupAt(popup, position, placement)` opens a `Popup` of the window's overlay next to a document position, through `Popup::openNear(*this, rectAt(position), placement)`. The popup's gap, align and flip-and-clamp rules apply. It returns null and opens nothing when the position is not on a laid-out visible row.

```cpp
auto& list = win.overlay().add<CompletionList>();   // a ListView that never takes focus on press
list.setPassThrough(&edit);                           // presses on the text still reach it
if (edit.openPopupAt(list, wordStart)) { /* drive it from a plug-in's keyDown */ }
```

The TextEdit tracks every popup it opened this way until the popup closes or is destroyed:

- it maps the position through every document change;
- from `afterLayout()` it re-places the popup whenever the position's rect moved (a scroll, an edit, wrapping, folding, a resize, a font change), with `Popup::moveNear`, which does not raise it, so a menu opened later stays above;
- it closes the popup when the position leaves the visible rows (scrolled or folded away, the window shrunk) and on the document's reset or `setDocument`;
- a tracked popup found closed is dropped, never re-opened. `closePopups()` closes them all.

`caretRect()` is `rectAt` of the primary caret with its row affinity: the box under the drawn caret. The TextEdit never focuses these popups, so typing goes on editing. The host keeps their contents unfocusable on press and drives them by keys from a plug-in. Escape and Back go first to the topmost dismissible popup, so a dismissible completion list closes before Escape collapses carets or closes the find bar.

**Hover.** A mouse or pen resting without a button over a cluster for `kHoverSeconds` (0.5 s) emits `hoverRested(position, clusterRect)` from `afterLayout()`. Past a line's end, over the gutter, the scrollbars or the padding there is no cluster, so nothing is reported, and nothing rests while an IME composition is shown. Touch never hovers. After a `hoverRested`, `hoverEnded` is emitted once when the hover ends: the pointer moves to another cluster or leaves the text box, a key, typed text or a press reaches the TextEdit, the view scrolls, the text changes, the view moves another cluster under the still pointer (a fold, wrapping, a resize or a font change), or the document is reset or replaced. Moving the pointer toward a hover card ends the hover too, so wait briefly after `hoverEnded` before closing the card, and keep it open while the pointer is over it.

**viewChanged** is emitted from `afterLayout()` after a layout in which positions on screen may have moved: a scroll, an edit, a fold, wrapping, a resize, a font change, and the first layout. It may fire more often than strictly needed; treat it as "check your placements".

**The context menu.** In a window, the TextEdit keeps its own `Menu` in the overlay and installs it with `setContextMenu`. Each time it opens it is refilled: Undo, Redo, a separator, Cut, Copy, Paste, a separator, Select All and Find..., each enabled per state (read-only leaves out Undo, Redo, Cut, Paste and the first separator). Then `contextMenuOpening(menu, caret)` lets the host add items, such as the code module's "Go to Definition". The items run as input, so `selectionChanged` and `edited` follow.

- A secondary press on the text outside every non-empty selection first moves the caret there (one caret).
- The menu opens only for the text itself. A right click in the gutter opens no menu (`gutterPressed` reports it), and one on the find bar opens the edit menu of the field under it, or elsewhere on the bar goes to the TextEdit's parents.
- A host that sets its own menu with `setContextMenu` gets neither the refill nor the signal. `setContextMenu(nullptr)` does not turn the menu off: the TextEdit installs its own again at the next context click, context key or layout.
- While the own menu is on, a menu set on an ancestor (a panel-wide menu) does not open over the text. `setEditMenu(false)` turns the own menu off: the TextEdit removes it and builds none, and a context click on the text opens the host's `setContextMenu` menu or the nearest ancestor's, as over any widget (the secondary press still places the caret; the gutter still opens none). `setEditMenu(true)` builds it again.
- A plug-in whose `pointerDown` consumes a secondary press stops that click's menu (a peek popup may take right clicks for itself). The context-menu key still opens it.

## 14. Input plug-ins and the edit API

A plug-in (`TextEditPlugin`) sees keys, typed text and presses before the TextEdit does, and follows its edits and selection changes. Auto-indent, bracket and quote pairing and completion keys are plug-ins.

```cpp
class Pairer final : public wb::TextEditPlugin {
public:
    bool textInput(wb::TextEdit& te, std::string_view text) override {
        if (text != "(") return false;
        te.insertText("()");                                // one undo step with the typing run
        const wb::TextPosition c = te.caret();
        te.setSelection({{c.line, c.column - 1}, {c.line, c.column - 1}});  // between the pair
        return true;                                        // consumed: the TextEdit inserts nothing
    }
};
edit.addPlugin(std::make_shared<Pairer>(), 10);
```

**Adding and removing.** `addPlugin(plugin, priority)` runs `attached` and adds it; adding one twice throws `std::logic_error`, null throws `std::invalid_argument`, and a throwing `attached` leaves it out. `removePlugin(plugin)` runs `detached`. `plugins()` lists them in call order.

**Order.** Hooks are called in descending priority (ties in the order added) over a snapshot: a plug-in added or removed during a hook takes effect at the next event, and a removed one is not called again. The first `keyDown`, `textInput` or `pointerDown` returning true consumes the event: the TextEdit does nothing with it and later plug-ins are not asked.

| Hook | Called | Read-only |
|---|---|---|
| `keyDown` | every key-down (repeats included) while focused and not composing, before the TextEdit's own keys, so Up/Down/Enter/Tab/Escape reach a completion plug-in first | yes |
| `textInput` | typed text, an IME commit and `typeText`'s text, before insertion; true means it inserted, transformed or dropped it | no |
| `pointerDown` | a mouse or pen press on the text (not the gutter, scrollbars or a fold box), with the position under it, before the caret moves; the window has already focused the TextEdit; a consumed secondary press opens no context menu for that click | yes |
| `edited` | once at the end of an input event or public edit command that edited | (no edits) |
| `selectionChanged` | before each `selectionChanged` signal | yes |
| `attached`, `detached` | from `addPlugin` and `removePlugin` only | |

The end of an input event (and of a public edit command, a find-bar or context-menu action) runs, in order: the plug-ins' `edited` hooks (when it edited), the plug-ins' `selectionChanged` hooks and the `selectionChanged` signal (when the selections changed), then the `edited` signal.

**The edit API.**

- `applyEdits(edits, selectionsAfter, merge)`: one `TextDocument::applyEdits` with this view's selections before. Overlapping ranges throw `std::invalid_argument` and change nothing. With `selectionsAfter` empty, the current selections are mapped through the edits. It returns each inserted text's final range, and is refused (returns empty) in read-only mode.
- `insertText(text, merge)`: typing's insertion at every selection, without the `textInput` hooks.
- `typeText(text)`: the whole typing path, hooks included, for hosts, tests and on-screen keyboards. From inside a `textInput` hook it throws `std::logic_error` (recursion).
- `runAsInputEvent(fn)`: runs `fn` as an input event of the TextEdit, for code reacting to input the TextEdit does not see, such as a completion list's double click. Edits inside follow the in-event rules below. At the end, when something changed, the `edited` and `selectionChanged` hooks run and each signal is emitted once. No `textInput` or `keyDown` hook is called. A nested call joins the outer event, and `fn` may remove the TextEdit.

Edits made inside an input event (from a hook, or a handler the event runs) are part of that event: one `edited` at its end and one undo step. Every recorded edit after the event's first is recorded with `EditMerge::Join`, so a pairer's `)` after a typed `(` and an `edited` hook's edit after Enter join the event's step, while a run of typed letters still merges into one. Called by code outside an event, `applyEdits` and `insertText` emit nothing, and `Join` there records as `Never`. `typeText` outside an event emits `edited` once, as `paste` does.

**Selections and undo inside an event.**

- After an edit of the current event, `setSelection` and `setSelections` keep the typing run and replace the step's selections-after, so redo restores the carets a plug-in placed (auto-indent, a completion's accept).
- In an event that recorded no edit, they end the run as any caret move does. So a pairer types over its closer by retyping it (`applyEdits` replacing `)` with `)`, `EditMerge::Typing`) and then moving the caret past it: "f(x)y" stays one step.
- A plug-in that jumps elsewhere after its edit and wants the next typing in a new step calls `document().breakUndoMerge()`.
- A completion accept is recorded with `EditMerge::Typing` and edits every caret, so it joins the typing it completes. `Join` as an event's first edit would make a step of its own.
- An `edited` hook may edit (it joins the event's step and `edited` is not called again), but should not after an undo or redo, where there is no step to join. The idiom: `te.document().canRedo()` is true after an undo or redo and false after any recorded edit.

**Errors and lifetime.** Hooks may throw: the exception propagates out of the event after the TextEdit's state is consistent, the event's later hooks and signals are skipped, and an `edited` the event owed is emitted at the end of the next event. Hooks may edit, change the selections, add or remove plug-ins, or remove the TextEdit; every call site holds a `Context::DispatchGuard` and checks that the TextEdit is still alive. `detached` is not called when the TextEdit is destroyed: a plug-in holding resources tied to it (a popup, connections, a `TextEdit&`) connects to `TextEdit::destroyed` in `attached` and lets them go there. A plug-in the TextEdit solely owns is destroyed during its teardown, so its destructor must not touch the TextEdit. A plug-in holding a popup must also drop its pointer when the popup is destroyed, since a window's teardown may destroy the overlay first.

## 15. Building a code module

`widgetbox::code` adds lexers, highlighting, completion, diagnostics and the rest from these hooks: the [code module guide](code.md) covers what it delivers and how to use it (its Highlighter, plug-ins, language services and `CodeEditor`). This section is the recipe for building such a module, and the contract it was built against. The contract test (`tests/core/test_text_code_contract.cpp`, with a toy lexer, highlighter and completion plug-in in `tests/core/text_code_toy.hpp` built from public headers only) builds each need below; a counted test types with every hook loaded on a 10 000-line file.

| Code-module need | Hook |
|---|---|
| Highlighters with incremental re-lex from the changed line until the lexer state matches | `TextDocument::changed` (`before`/`after` give the first changed line and the line delta; the host keeps per-line lexer state, shifted by the delta), `spanLayer` + `setLineSpans`, `visibleLines`/`visibleLinesChanged` to lex the shown lines first and the rest in idle slices (a Context timer) |
| Built-in lexers for Lua, Python, C++, C# and their colours | span classes themed as `TextSpan.<class>` (the code module adds the built-in rules for its classes) |
| Auto-indent and bracket and quote pairing plug-ins | `TextEditPlugin::keyDown` (Enter, Backspace between a pair), `textInput` (an opening character, typing over an auto-inserted closer), `applyEdits`/`insertText` with `EditMerge::Typing` (the pair is one undo step with the typing) |
| Completion lists | `textInput`/`keyDown` triggers, `openPopupAt(list, wordStart)`, `keyDown` routing Up/Down/PageUp/PageDown/Enter/Tab while open, Escape through the popup's dismissal, `applyEdits` to accept, `viewChanged` and the tracked re-placement, `closePopups` |
| Diagnostics (error and warning squiggles) | `decorationLayer` + `setDecorations` (Squiggle, classes `error`, `warning`, `info`, `hint`, tooltips), gutter markers (`addGutter`, `setGutterMarker`) |
| Hover info | `hoverRested`/`hoverEnded`, `openPopupAt` |
| Signature help | `textInput` (`(` and `,`), `openPopupAt(..., Placement::Above)` |
| Go-to-definition | `pointerDown` reading `PointerEvent::mods` (Primary), `keyDown` (F12), `contextMenuOpening` (an item in the TextEdit's own menu); `setSelection` + `revealPosition` (or the host opens another document) |
| LSP document sync | `TextDocument::changed` (`before` range and `inserted` text, `revision()`), `utf16Column`/`fromUtf16` |
| Whole-document formatting (the server's format request) | `applyEdits` with every returned edit (one undo step) |
| Semantic tokens from the server | a second span layer with a higher priority |
| Folding ranges from the server or by indentation | `setFoldRegions`, `indentFoldRegions` |
| Bracket-match and occurrence highlights | `selectionChanged` (plug-in or signal), `setDecorations` with Box or Highlight |
| Host-supplied sources (engine API symbols) | the same hooks; nothing TextEdit-specific |

**The highlighter pattern** (the toy in `text_code_toy.hpp`):

- Keep, per line, the lexer state the line was lexed with and the state at its end. Shift the table through `changed` by its line delta.
- In `changed`, re-lex synchronously from the change's first line until a line's entering state equals the one it was lexed with, or until the view's end. `setLineSpans` is not a document edit, so it is allowed there. `changed` fires once per change, last to first; `TextChange::remaining` is 0 on the edit call's last change, so collect the touched lines and re-lex each once there (a deferred re-lex, after the call, would leave one stale frame). A hundred carets typing one letter re-lex at most a hundred lines, plus the lines whose state changed.
- Lex far jumps lazily. From `visibleLinesChanged`, lex up to the view's end at once only when that is near what is already lexed. Leave a far jump to an idle 0-delay Context timer that lexes a fixed number of lines per update, so no update lexes thousands of lines. The shown lines get their spans a frame or two later.
- On the document's reset, start over; compare `spanGeneration()` in every handler too, since `setDocument` emits nothing.

Typing with every hook loaded (spans on every line, 2 000 decorations, 1 000 markers, 500 folds, a re-lexing highlighter and a completion plug-in) costs the visible rows plus the re-lexed lines, with or without the completion list open (`tests/core/test_text_hooks_perf.cpp`).

**Out of scope**: inline widgets and hints drawn between characters (inlay hints, code lens), a minimap, per-span font sizes and italics, sticky scroll, a breakpoint UI (markers and `gutterPressed` are its parts), and split views inside one TextEdit (two TextEdits sharing a document do it).

## 16. Statistics

`stats()` returns a `TextEditStats` of counters, and `resetStats()` zeroes them. They are for counted tests and profiling.

| Counter | Counts |
|---|---|
| `linesLaidOut` | each line (re)laid out |
| `chunksMeasured` | each `caretStops` call for a chunk |
| `segmentsShaped` | each `TextCache::shape` of a segment (a chunk's part on one row) |
| `segmentsBuilt` | each segment made by wrapping instead of kept from the line's previous layout |
| `wrapLinesMeasured` | each line split into wrapped rows |
| `textBytesRead` | the bytes the view copied out of the document |
| `selectionsMapped` | each selection moved through a document change |
| `lineLengthsRead` | each line length asked of the document |
| `lineEntriesMoved` | each per-line table entry moved as lines are added or removed |
| `linesSearched` | each line searched to its end by the find highlights |
| `searchSteps` | the steps those searches took |
| `findItemsMapped` | each match and pending piece moved through a batch of changes |
| `matchesPainted` | each match painted |
| `spansMapped` | each span moved through a document change one by one (those on the change's first and last lines) |
| `decorationsMapped` | each decoration a document change visits (section 10) |
| `decorationsPainted` | each decoration whose rects were made for a row in view |
| `markersMapped` | each gutter marker a document change visits (section 11) |
| `foldsMapped` | each fold region a document change visits (section 12) |
| `spanCompactions` | each pass that rebuilds a span layer's pool (section 9) |

`TextEdit::spanMemoryBytes()` is a diagnostic of the same kind: the bytes the span layers hold (section 9).

The header defines each counter exactly. Treat them as diagnostics, not API promises: their values may change from release to release as the implementation does.
