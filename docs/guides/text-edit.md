# TextEdit and TextDocument

Layer 2e-1 adds a general multi-line text editor, usable on its own for logs, consoles, notes and descriptions:

- `TextDocument` (`<widgetbox/text_document.hpp>`): the text, its changes and its undo history. It has no widget and no `Context`.
- `TextEdit` (`<widgetbox/text_edit.hpp>`): a view of a document. It keeps the selections, the layout and the find state, and has a find and replace bar (`TextFindBar`).
- Search (`<widgetbox/text_search.hpp>`): `SearchPattern`, `findAll` and `findNext`, for literal text and regular expressions, with or without a view.

All of it lives in `widgetbox::core`. The `widgetbox_editor_shell` example's Console (read-only, a log) and Notes (editable, with the find bar) panels are TextEdits. The theme parts (`TextEdit`, `TextFindBar`, `FindToggle`, `Label.find-error`) are in the [theming guide](theming.md), section 2. The extension hooks (styled ranges, decorations, gutters, folding, anchored pop-ups, input plug-ins) come in Layer 2e-2.

```cpp
auto& notes = panel.add<wb::TextEdit>("first line\nsecond line");
notes.setWrapMode(wb::WrapMode::Viewport).setPlaceholder("Notes");
notes.onEdited([&] { markDirty(); });

auto& log = panel.add<wb::TextEdit>();
log.setReadOnly(true).setLineLimit(10000);
log.appendText("Build started");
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

1. `adjusting`: views map their selections (and, in 2e-2, their anchored data) here, so every `changed` handler sees every view consistent.
2. `changed`: host code (a highlighter, a dirty flag) uses this one.

A `TextChange` holds the replaced range before the change, the inserted range after it, views of the removed and inserted text (valid during the emission only), and the document's new `revision()`. `setText` emits `reset` instead (no `changed`). An edit, `setText`, `undo`, `redo` or `compact` from inside an `adjusting`, `changed` or `reset` handler throws `std::logic_error`. A handler may throw (the change is still applied and emitted; the first exception is rethrown at the end of the call) or destroy the document (the call stops touching it and returns an empty result).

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

Primary is Ctrl, or Cmd in Apple modifier mode (`Context::appleModifiers()`), without Alt, as in TextField. Keys act while the TextEdit is focused.

### Moving and selecting

| Keys | Action |
|---|---|
| Left, Right | one caret stop (a whole cluster), crossing line ends; with a selection and no Shift, collapse it to its start or end |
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
- **Touch** never selects (long-press selection, with handles, is Layer 4): a pan scrolls, and a tap that did not pan puts the caret where it lifts. Until then a read-only log on a phone cannot be selected or copied by touch.

### Editing

| Keys | Action |
|---|---|
| typed text | replaces every selection |
| Backspace, Delete | the selection, else one caret stop (Backspace removes a whole cluster), joining lines at a line's ends; Primary: to the word's edge |
| Enter, Shift+Enter | inserts `"\n"` (with Ctrl, Cmd or Alt it is left to the host) |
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
- `setLineLimit(n)` (0, the default: none) removes the oldest lines past `n` in the same edit as the append that passes it. That edit is not only an end-append, so it clears the undo history. The view keeps the user's place while trimming (section 5, scroll anchoring).
- `edited` is never emitted for `appendText`, `setText` or edits made through the document. It is emitted only for the user's edits, and for `cut`, `paste`, `undo`, `redo`, `replaceCurrent` and `replaceAll`.

A console that adds one message per line, with the newest last:

```cpp
void say(wb::TextEdit& console, const std::string& text) {
    console.appendText(console.document().length() > 0 ? "\n" + text : text);
}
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

The caret moves by caret stops, so it never lands inside a cluster or a code point. Backspace removes a whole cluster.

### Wrapping and its break rules

`setWrapMode(wb::WrapMode::Off)` (the default) scrolls horizontally. While wrapping is off the content is as wide as the widest line laid out so far, so it grows as lines are seen. `WrapMode::Viewport` breaks each line into rows as wide as the text box and scrolls vertically only.

Rows break, from each chunk's caret stops, at a tailored subset of UAX #14:

- after a run of spaces or tabs, which hang past the edge rather than start a row;
- after `-` or U+2010 when a letter or digit follows;
- before and after ideographs, kana, Hangul syllables and fullwidth forms;
- never before closing brackets and punctuation (`) ] } , . ; : ! ?` and their CJK forms), nor after opening brackets (`( [ {` and their CJK forms);
- a word wider than the row breaks at the last caret stop that fits.

Every row holds at least one caret stop and every line at least one row. Continuation rows start at x 0, and a tab there aligns to the row's start.

After a width, font or wrap-mode change, every line's row count is first an estimate: `ceil(bytes * 0.6 * fontSize / width)`. The scrollbar is right on average at once. The visible lines are measured exactly at each layout, and the rest are measured `kWrapBatchLines` (512) per update, by caret stops only, until none is estimated.

### Scroll anchoring

Row counts can change above the first visible row: an estimate refined, a width change, an edit above the view, or `appendText` trimming the oldest lines. Whenever they do, the next layout keeps the first partly visible row's text at the same y, with wrapping on or off. An insert exactly at that row's start pushes the top line down. `setScrollOffset`, a reveal and following the tail take precedence over anchoring, but a scroll by input made in between is kept.

The caret stays visible after every edit by input. `revealPosition(p)` scrolls the least amount that shows a position, at the next layout. `positionAt(windowPoint)` and `rectAt(position)` convert between window points and positions; `rectAt` is nullopt for a row outside the laid-out viewport.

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
- ASCII case folding only.

## 7. The find bar

`openFind(withReplace)` (Primary+F; Primary+H with the replace row) creates the bar on first use, over the viewport's top-right corner. If the primary selection is non-empty, on one line and at most 1000 bytes, it becomes the find text (escaped when the regex toggle is on). The find field is focused with its text selected.

The bar:

- The first row holds the find field, the toggles "Aa" (match case), "W" (whole word) and ".*" (regular expression), and the close button.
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

## 8. Statistics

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

The header defines each counter exactly. Treat them as diagnostics, not API promises: their values may change from release to release as the implementation does.
