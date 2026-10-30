# The code module (`widgetbox::code`)

Layer 2f-1 adds `widgetbox::code`, an optional library that turns a `TextEdit` into a code editor: syntax highlighting with hand-written incremental lexers for Lua, Python, C++ and C#, auto-indent, bracket and quote pairing and line commands, and a language-service interface through which the host adds completion (with snippets), diagnostics, hover cards, signature help, go-to-definition and formatting. It is built from TextEdit's public hooks alone (the [TextEdit guide](text-edit.md), sections 8 to 15), so everything here is something a host could have written; the toolkit is complete without it. The LSP client that plugs a language server into the same interface is Layer 2f-2.

```cpp
#include <widgetbox/code.hpp>

auto& edit = panel.add<wb::TextEdit>(source);
wb::code::CodeEditor code(edit, {.uri = "file:///game/main.lua", .lexer = wb::code::lexerForPath("main.lua")});
code.addService(std::make_shared<MyEngineApi>(ctx));  // a wb::code::LanguageService of the host's
```

The `widgetbox_editor_shell` example's Script panel is a Lua editor with a host service for a game's `Engine` API (section 6 walks through it), the `widgetbox_theme_switcher` example colours a C++ sample from its theme files, and the mobile smoke app highlights a line of Lua on the phone.

## 1. The module and its target

- **Target.** `option(WIDGETBOX_CODE ... ON)` builds `widgetbox_code` (alias `widgetbox::code`, a static library like the rest) from `src/code/`. It links `widgetbox::core`, and `widgetbox::text` when that is built (for the embedded code font, section 9); it never links SDL. Its sources include only `widgetbox/...` public headers: no `src/core` path. The CI job `nocode` builds the toolkit with `-DWIDGETBOX_CODE=OFF` (every core, text and SDL test, the examples and the mobile smoke app pass without it) and the module with `-DWIDGETBOX_TEXT=OFF` (no embedded font) through the install check.
- **Headers.** `<widgetbox/code.hpp>` includes `code/lexer.hpp`, `highlighter.hpp`, `editing.hpp`, `language_service.hpp`, `snippet.hpp`, `code_editor.hpp` and `code_font.hpp`. `<widgetbox/widgetbox.hpp>` does not. Namespace `wb::code`.
- **Install.** The package component `code`: `find_package(WidgetBox CONFIG REQUIRED COMPONENTS sdl3 code)` then `target_link_libraries(app PRIVATE widgetbox::code)`. It depends on `core`, and on `text` when it was built with the font.
- **Threads.** Everything in 2f-1 runs on the UI thread. A service that works on another thread posts its answer to the UI thread before calling the `Reply` (2f-2's LSP client does).
- **Nothing in layout or paint.** All module code runs from plug-in hooks, document and TextEdit signals, and Context timers, and every public mutator that can reach widgets holds a `Context::DispatchGuard`. Host code (lexers, services, signal handlers) may throw, re-enter, or destroy the editor or the TextEdit; the module checks it is still alive after every call into host code, and an exception propagates with its state consistent.

Core grew a few calls for the module, usable by any host that pushes data into a TextEdit (README release notes): `TextChange::remaining` (the changes still to come in the same `applyEdits`, undo or redo, so a handler batches per edit call), `TextEdit::spanGeneration()` (changes whenever the TextEdit drops every span: `setDocument`, even back to a document shown before, and the document's reset), `TextEdit::runAsInputEvent(fn)` (runs host code as an input event: `edited` is owed once, the caret revealed, the plug-ins' edit-joining rules apply) `TextEdit::spanMemoryBytes()` (the span layers' storage) and `TextEdit::pointerMoved` (the cluster under a hovering pointer as it changes, so the hover card follows the pointer between rests). `wb::text::FontSystem` gained `hasFamily`.

**Span budgets.** Each span layer keeps its spans in one pool per layer: a line's spans sit in a slot of a capacity class (1, 2, 3, 4, 6, 8, 12, 16, then about 1.5 times larger), reallocated only when they outgrow it, and the pool is compacted in one pass when more than half of it is free (and the free part is at least one span per 8 lines), so a highlighted document costs about 26 bytes a line with one span and 90 with five. A line keeps at most `TextEdit::kMaxSpansPerLine` (65 535) spans per layer: a Highlighter on a line of more spans loses the tail, dropped after sorting. `lineSpans` is valid only until that layer's spans or the document next change.

## 2. Lexers

A `Lexer` is a stateless `const` object that lexes one line at a time:

```cpp
LexState lexLine(std::string_view line, LexState in, LexContext& ctx, std::vector<TextSpan>& out) const;
```

It clears `out`, fills it with spans whose `cls` is a 1-based index into `classes()`, sorted, non-overlapping and inside the line, and returns the state the next line is entered with. The built-ins are `luaLexer()` (Lua 5.4), `pythonLexer()` (Python 3.12), `cppLexer()` (C and C++26) and `csharpLexer()` (C# 12), one shared instance each; `lexerForName("lua" | "python" | "cpp" | "c" | "c++" | "csharp" | "cs" | "c#")` and `lexerForPath("x.hpp")` find them (ASCII case-insensitive; null for anything else). Each lexer's `name()` is its LSP language id: `lua`, `python`, `cpp`, `csharp`.

**The class vocabulary.** `keyword`, `type`, `builtin`, `constant`, `function`, `number`, `string`, `escape`, `comment`, `preprocessor`, `decorator`. The built-in themes style each as `TextSpan.<class>` (section 9). A lexer may use any subset, and a host lexer any names: a class without a theme rule paints as plain text.

**State packing.** `LexState` is 64 bits; 0 is the start state (the first line, and any line outside every multi-line construct). A lexer packs its own kind, depth and level bits, and may keep a `LexContext` id in bits 32 to 62. The built-ins carry, for example, a Lua long bracket's exact level, a stack of nested string and f-string frames (Python 3.12, C# 11 raw and interpolated strings), a C++ raw string's delimiter, a `#if 0` region's depth, and a backslash continuation.

**`LexContext`.** What a state cannot pack (a raw-string delimiter, a stack of frames) is interned: `intern(text)` returns an id from 1, the same id for the same text, and `text(id)` gives it back. One context serves one highlighted document (the Highlighter owns one and clears it whenever it starts over), so states round-trip exactly. It refuses strings over `kMaxInterned` (64) bytes with id 0.

**Lossy states.** A lexer sets `kLexStateLossy` (bit 63) in a state that cannot carry everything that affects later lines: an interned string refused (two different over-long delimiters would otherwise pack the same state), nesting past a lexer's frame cap (64 frames: the deep part is one string span, and its closers on the line still pop it), or a saturated bracket count (a Python f-string field's 63rd open bracket, a C# hole's 16 383rd). `lexStatesMatch(a, b)` is true only for equal states that are not lossy, so a lossy state matches nothing, not even itself, and the Highlighter re-lexes past it. Compare states with it, never with `==`. A lexer entered in a lossy state still lexes sensibly (say, as an unterminated string).

**The one-pass rule.** `lexLine` is a single forward pass over the bytes: every step consumes at least one byte and look-aheads consume or skip what they read, so it is linear in the line's length (a 1 MB line of any pattern lexes well inside a test timeout). It accepts any bytes: unterminated strings and comments, NUL and control bytes, U+FFFD, a lone backslash at the end. CRLF never reaches it (the document normalises). Identifiers are ASCII letters, digits, `_` and every byte from 0x80, so UTF-8 identifiers stay whole.

**What the built-ins decide by context.** A function is an identifier followed (after blanks) by `(` that is not a keyword, or the name after `function`/`def`. Python's `match` and `case` are keywords only on a line whose first token they are and whose logical line ends in a top-level `:`; `type` only as a line's first token followed by a space and then neither `=`, `.` nor `(`. Lua's `<const>`/`<close>` are keywords only after a local name in a `local` declaration. C++'s `override` and `final` are keywords after a declarator's `)` (and the `const`, `volatile`, `noexcept`, `&` or `&&` after it), and `final` after a class name, qualified ones included (`struct A::B final`). `#if 0` (and `#if false`) to its `#else`/`#elif`/`#endif` is a comment; an `#elif 0` at its depth keeps it dead. C#'s `file` is a keyword only as a type modifier, and `get`/`set`/`init`/`add`/`remove` only before `;`, `{` or `=>`; the text after `#region`, `#endregion`, `#error`, `#warning` and `#pragma` is one span.

**`LanguageConfig`** (`config()`) tells the editing plug-ins about the language: the line and block comment strings, the bracket pairs, the quote characters, the identifiers that may stand before a quote and still open a string (`stringPrefixes`: Python's `f`, `rb`; C++'s `u8`, `R`), whether a quote typed after two of it opens a triple-quoted string (`tripleQuotes`: Python, C# raw strings), and the words that start a statement whose block may follow on its line (`compoundKeywords`: Python's `if a: pass`). Two more virtuals serve auto-indent: `indentChange(line, in, ctx)` (only its sign counts: the default is +1 after an opening bracket at the line's end or left open, -1 after closing one opened on an earlier line, outside strings and comments) and `dedentsLine(trimmed)` (the default: the line starts with a closing bracket). Lua and Python add their block keywords (whole words only).

**Writing a host lexer.** A variant such as Luau is the host's: implement `Lexer`, usually by wrapping a built-in and adjusting what differs, then hand it to the Highlighter or `CodeOptions::lexer`.

```cpp
// Luau: Lua plus type annotations, `continue`, compound assignment and backtick strings.
class LuauLexer final : public wb::code::Lexer {
public:
    std::string_view name() const override { return "luau"; }
    std::span<const std::string_view> extensions() const override { return kExtensions; }
    std::span<const std::string_view> classes() const override { return lua_->classes(); }
    const wb::code::LanguageConfig& config() const override { return lua_->config(); }
    wb::code::LexState lexLine(std::string_view line, wb::code::LexState in, wb::code::LexContext& ctx,
                               std::vector<wb::TextSpan>& out) const override {
        const wb::code::LexState next = lua_->lexLine(line, in, ctx, out);
        // One forward pass over the line again: re-class `continue` and `type` outside the
        // spans Lua gave (its strings and comments), in place, keeping `out` sorted.
        ...
        return next;
    }
    int indentChange(std::string_view l, wb::code::LexState in, wb::code::LexContext& c) const override {
        return lua_->indentChange(l, in, c);
    }
    bool dedentsLine(std::string_view trimmed) const override { return lua_->dedentsLine(trimmed); }

private:
    static constexpr std::array<std::string_view, 1> kExtensions{".luau"};
    std::shared_ptr<const wb::code::Lexer> lua_ = wb::code::luaLexer();
};
```

A new multi-line construct needs bits of its own in the state: keep the base lexer's state in the low bits and add yours above them (or intern a small struct), and set `kLexStateLossy` whenever you cannot pack what the next line needs. Test it as the built-ins are: goldens of `class:text` spans, a whole-document oracle (lexing the document line by line from 0 must give the same states as re-lexing after random edits), and hostile lines.

## 3. The Highlighter

`Highlighter(TextEdit&, std::shared_ptr<const Lexer>, int priority = 0)` keeps the TextEdit's `"syntax"` span layer coloured. The host owns it (`CodeEditor` owns one for you); one per TextEdit. It interns the lexer's classes with `spanClass`, keeps per line the state the line was lexed with and the state at its end (16 bytes a line), and works in three places:

- **Edits.** Per edit call (`TextChange::remaining` marks the last change of an `applyEdits`, undo or redo), each change shifts the states and marks its first line; at the call's end the marked lines are re-lexed once each, in order (500 carets on one line lex it once), from each until a line's entering state matches the one it was lexed with (`lexStatesMatch`) or the view's end. Inserted lines are not exempt: a 10 000-line paste lexes at most the view at once. An edit above the view re-lexes at most `kSyncLines` (200) lines at once, one below it only its first line. The rest goes to the idle timer.
- **View moves** (`visibleLinesChanged`: a scroll, a jump, a paste or undo that moved the view): the view is lexed at once, as the right prefix when its end is at most `kSyncLines` past the lexed prefix, else speculatively (its first `kSyncLines` lines from their stored or zero states), so no shown line is painted unlexed in the frame that shows it.
- **Idle.** A 0-delay Context timer lexes per update at most `kIdleLines` (2000) lines and stops after the line that reaches `kIdleBytes` (256 KiB). Visible lines first: when the view is past the lexed prefix the slice lexes the shown lines speculatively, then extends the prefix, re-lexing a speculative line only if its entering state turns out different.

**Convergence.** Lines past the re-lexed ones keep their old spans until the right prefix reaches them, so shown lines below a state change made off-screen (an edit above the view, in another view of the document, or on the document directly) take on the change over later idle updates, about distance / `kIdleLines` of them. They never show a state they were not lexed with.

**Starting over.** Construction, the document's reset (`setText`), `setDocument` and `setLexer` clear the layer and the `LexContext`, lex the view and restart the idle timer, which skips its first update so the frame that shows a newly opened file lexes only what it shows. `setDocument` emits nothing, so every handler compares the document's identity (`TextDocument::id()`), its revision and `TextEdit::spanGeneration()` and starts over on a difference (an A-B-A `setDocument` keeps the document but drops the spans). A null lexer clears the layer and lexes nothing.

**Queries and stats.** `complete()` (every line lexed and right), `stateAt(line)` (the entering state of a line in the right prefix), `context()`, and `stats()` (`linesLexed`, `bytesLexed`, `idleSlices`) for counted tests. A lexer that throws propagates from the edit, command or `Context::update`; the line it was lexing counts as not lexed. After `TextEdit::destroyed` the Highlighter is inert; its destructor clears its layer while the TextEdit is alive.

Budgets (counted, `tests/code/test_highlighter_perf.cpp`): a keystroke lexes its line's bytes; opening a 100 000-line file lexes the view plus at most `kSyncLines` in the first frame, then `kIdleLines` per update, each line once; a 10 000-line file of each language completes in one pass.

## 4. Editing plug-ins

Three `TextEditPlugin`s, each constructed with the lexer whose `config()` and indent rules it follows and an optional `Highlighter*` on the same TextEdit (through which it knows strings and comments and a line's entering state; without one, auto-indent lexes from state 0 and pairing applies everywhere). Default priorities in `CodeEditor`: pairing 50, auto-indent 40, line commands 30. Every command applies at every selection as one undo step that restores the selections it began with, does nothing in read-only mode (its key then bubbles), never runs during an IME composition, and never pairs or dedents text of more than one character (an IME commit, a paste through `typeText`).

**`AutoIndentPlugin`.** Enter inserts `"\n"` and the line's indent, one unit more when `indentChange` of the text before the caret is positive, one less when negative. Between a bracket pair (`{|}`) the closer goes to its own line at the line's indent with the caret on an indented line between. C and C# Enter after an unclosed `(` indents one unit. Enter inside a string never splits a `{}` pair (the closer stays where it is). Whitespace Enter left on a line that stays blank is removed once no caret is on it. The unit is the TextEdit's (`'\t'`, or `indentWidth()` spaces after `setIndentUsingSpaces`); an indent of mixed blanks is rebuilt in the unit's style. **Electric dedent** removes one unit, once per line, never inside a string or comment, and only from a line deeper than where it belongs (the previous non-blank line's indent when that line opens a block or starts with a compound keyword, else one unit left of it): at once for a typed closing bracket on a line of only whitespace, and for a keyword (Lua `end`/`else`/`elseif`/`until`, Python `else`/`elif`/`except`/`finally`) when the next typed character is not an identifier byte, or on Enter (Python also on `:`). So `elsewhere` and `endpoint` keep their indent.

**`PairingPlugin`.** Typing an opener or a quote with every selection empty inserts the pair at every caret, carets between, as one undo step with the typing, when every caret allows it: not inside a string or comment, the next character a blank, the line's end or one of `;:.,=}])>` (VS Code's set), and for a quote the previous character neither the same quote nor an identifier byte (unless the identifier before the caret is a string prefix: `f"`, `u8"`). With triple quotes, a quote after two of it inserts three more. With every selection non-empty, an opener or quote wraps each selection, which stays selected. A closer the plug-in inserted (by pairing or wrapping) is typed over; Backspace between an empty inserted pair deletes both. The plug-in forgets an inserted closer when no caret is left on its line, the document is replaced or reset, or the text at the pair changes otherwise than between its ends.

**`LineCommandsPlugin`** and the free functions (for menus and hosts; each returns whether it edited):

| Key | Call | Does |
|---|---|---|
| Alt+Up, Alt+Down | `moveLines(te, -1 / +1)` | moves the touched lines past the next one; blocks of adjacent touched lines move together, the selections with their text; a folded region moves (or is stepped over) as one unit, still folded; nothing at the document's edge (the key is still consumed) |
| Primary+Shift+D | `duplicateLines(te)` | copies each block below itself (a folded region it starts, whole); the selections go to the copies |
| Primary+/ | `toggleLineComment(te, config)` | uncomments when every non-blank touched line starts with the line comment after its indent (one space after it removed too; Lua's `--[[` does not count), else comments every non-blank line at the block's smallest indent in display columns, with a space after the marker; a selection of whole lines stays a selection of whole lines, covering the markers added |
| Primary+Shift+/ | `toggleBlockComment(te, config)` | wraps each non-empty selection (or the caret line's text after its indent) as `/* text */`, or unwraps it when it is wrapped |

The lines a selection touches exclude its last line when it ends at that line's start (as Tab's indent). Shift+Alt+Up/Down stay TextEdit's add-caret keys.

## 5. The language-service interface

A `LanguageService` is the host's source of intelligence; the editor talks to it only through these calls, on the UI thread:

| Member | Answers |
|---|---|
| `name()`, `features()` | a name for logs; the `Feature` bits it answers now: `FeatureCompletion`, `FeatureHover`, `FeatureSignatureHelp`, `FeatureDefinition`, `FeatureDiagnostics`, `FeatureFormatting` |
| `handles(doc)` | whether it serves this document (default: every one), asked at each open |
| `open(doc, sink)`, `close(doc)` | the document is shown; diagnostics go to `sink` until `close` returns |
| `completionTriggers(doc)`, `signatureTriggers(doc)` | the characters that ask for completion (default none; `"."`) and for signature help (default `"(,"`) |
| `complete`, `hover`, `signatureHelp`, `definition`, `format` | each takes a `Request` (the `DocumentInfo`, the document's `revision()`, a position) and a `Reply<T>` |

**Data.** `Diagnostic` (`range`, `severity` `Error`/`Warning`/`Information`/`Hint`, `message`, `source`, `code`), `CompletionItem` (`label`, `detail`, `documentation`, `filterText`, `sortText`, `insertText` (empty: the label), `snippet`, `range` (nullopt: the word before the caret), `additionalEdits`, `kind` in LSP's numbering), `CompletionResult` (`items`, `incomplete`), `HoverInfo` (plain `text`; a non-empty `language` makes it a code-only hover; `range`), `SignatureHelpInfo` (`signatures` of `label`, `documentation` and `parameters` as byte ranges in the label; `activeSignature`, `activeParameter`), `Location` (`uri`, `range`, and `columns`: `ColumnUnits::Utf8Bytes`, the default, as every range here, or `ColumnUnits::Utf16` for a range in another document the service could not convert, such as an LSP server's position in a file the client has not loaded), `DocumentInfo` (`uri`, `languageId`, the shared `document`, `tabSize`, `insertSpaces`; a new one for every document opened, so a service may key its state by its address), `TriggerKind` (`Invoked`, `Character`, `Incomplete`).

**Asynchronous replies.** A service may answer later, never, twice, or from inside the request. `Reply<T>` is copyable (every copy shares one state, owned with the editor); the first call delivers, and a second call, a call after the reply went stale, or a call on a default `Reply` does nothing. A reply goes **stale** when its answer can no longer be used: a newer request of the same kind to the same service, the caret or document moving on as the feature's rule says (a document replaced always), the service removed, or the editor or its TextEdit gone. The editor never waits: a service that never answers costs the typing nothing (section 11).

**`Reply::onStale(fn)`** lets a service cancel exactly the request that went stale (an LSP client sends `$/cancelRequest`): `fn` is called once, on the UI thread, never for an answered reply (at once on one already stale). The editor calls it from its own calls and handlers once its state is consistent. When a document change or reset made the reply stale (an edit, `setText`, a replacement the editor notices in a change), it runs after the edit call: from a job posted to the Context, or first thing in the editor's next call or handler if that comes sooner; never inside `TextDocument::changed` or `reset`. So it may edit and re-enter the editor, and its exception propagates from that job's `Context::update` (or that call) without hiding the change from any other listener. `diagnosticsChanged` caused by a document change or reset, and the services' `close` and `open` after a reset, are deferred the same way (section 7).

**Features and triggers are read at each decision** (each typed character, key, click and menu), never cached: a service may change them at any time (an LSP client offers nothing until its server runs).

**Diagnostics.** `DiagnosticSink::publish(diagnostics, revision)` replaces that service's diagnostics for the document. `revision` is the document's `revision()` they were computed for: the editor maps an older publish forward through the changes since (it keeps the last `DiagnosticSink::kMaxRevisionLag`, 256; an older one, or one from before the document opened, is dropped, as is a revision past the document's), and a publish made while an edit is still being delivered (from a `changed` handler that ran before the editor's) is applied at the end of that edit call.

**Several services** (`addService(service, priority)`: higher first, ties in the order added):

- completion: every answering service's items merged by priority, a later item with the same label and insert text dropped, at most `CodeEditor::kMaxCompletionItems` (2000) per answer and in all;
- hover: every answer's text in priority order, after the messages of the diagnostics at the position;
- signature help and definition: the highest-priority non-empty answer (a lower one shows only when every higher one answered empty);
- formatting: the highest-priority service offering it;
- diagnostics: the union.

## 6. A host service, step by step

The editor shell's `EngineApiService` (`examples/editor_shell/engine_api_service.hpp`) offers a game's scripting API to a Lua editor. It reads the text around the position itself (no parser) and answers every request at once.

```cpp
class EngineApiService final : public wb::code::LanguageService {
public:
    explicit EngineApiService(wb::Context& ctx) : ctx_(ctx) {}
    ~EngineApiService() override { ctx_.cancelTimer(timer_); }
    std::string_view name() const override { return "engine-api"; }
    unsigned features() const override {
        return wb::code::FeatureCompletion | wb::code::FeatureHover | wb::code::FeatureSignatureHelp |
               wb::code::FeatureDefinition | wb::code::FeatureDiagnostics;
    }
    std::string completionTriggers(const wb::code::DocumentInfo&) const override { return "."; }
```

1. **Open and close.** `open` keeps the `DocumentInfo` and the sink, connects to the document's `changed` (a `ScopedConnection`) to restart a 0.3 s Context timer that publishes again, and publishes once. `close` cancels the timer, disconnects and forgets the sink: the sink is valid only until `close` returns.
2. **Completion.** `complete` reads the request's line up to the position; when the word there follows `Engine.`, it answers the members as snippets, otherwise an empty result (an empty answer shows nothing):

   ```cpp
   result.items.push_back({.label = "spawn", .detail = "Engine.spawn(name, x, y)",
                           .insertText = "spawn(${1:name}, ${2:x}, ${3:y})", .snippet = true,
                           .kind = wb::code::CompletionKind::Function});
   reply(std::move(result));
   ```

   Typing `.` asks it (`TriggerKind::Character`), so `Engine.` lists every member and `Engine.sp` filters to `spawn` locally. Enter inserts `spawn(name, x, y)` with `name` selected; typing `"hero"` (the quote wraps the selection and its closer is typed over), Tab, `1`, Tab, `2`, Tab gives `Engine.spawn("hero", 1, 2)` with the caret after it.
3. **Hover.** The member under the position: `HoverInfo{signature + "\n" + doc, {}, memberRange}`. Its range keeps the card while the pointer stays on the word.
4. **Signature help.** A forward scan of the line to the caret (skipping strings) finds the innermost open `(` and counts its commas; when an `Engine` member stands before it, the answer is its signature with each parameter's byte range in the label and `activeParameter` set to the comma count.
5. **Definition.** On `Engine.<member>`, the location of the member's name in the script's own `local Engine = { ... }` line (same uri), so F12 selects it there; another uri would reach the host through `definitionRequested`.
6. **Diagnostics.** The timer's `publish` scans every line outside strings and comments for `Engine.<name>` with an unknown name and publishes Warnings ("unknown Engine member", source `engine-api`) with the document's revision. Publishing for the revision it read keeps the squiggles right even if more edits came first.

Its lifetime: the service is a `shared_ptr` the editor also holds; it is destroyed before the Context (it cancels its timer), and the `CodeEditor` before the TextEdit's window, all as locals of `main` declared after the `App`.

## 7. `CodeEditor`

`CodeEditor(TextEdit&, CodeOptions)` composes everything above on one TextEdit. It is a helper the host owns, not a widget; one per TextEdit (a second throws `std::invalid_argument` and changes nothing; the TextEdit is free again once its editor is destroyed).

**Options** (`CodeOptions`): `uri`, `languageId` (empty: the lexer's `name()`), `lexer`, `tag` (`"code"`, set only when the TextEdit has no tag), and the switches `autoIndent`, `pairing`, `lineCommands`, `lineNumbers`, `indentFolding`, `diagnosticsGutter` (all on).

**What it sets up.** A Highlighter on `"syntax"` (while there is a lexer), the editing plug-ins the options enable, a plug-in of its own (priority 100: completion and the cards' keys, Primary+click, F8) and the snippet session's (90), a `"snippet"` decoration layer (20), a `"diagnostics"` decoration layer (10) and gutter column one line height wide (re-added at the new height when the line height changes), line numbers, folding by indentation (`indentFoldRegions(document, tabWidth())` at attach and `kFoldRefreshSeconds`, 0.3 s, after the last change; a refresh rescans only the top-level blocks the changes touched, from the last line without indentation before them to the first one after them, and the whole document only after a reset, a replacement or a tab width change: `Stats::foldLinesScanned`), the tag, and the code font (registered at construction, or at the first `visibleLinesChanged`). Its three popups (the completion list, the hover card, the signature hint) are created lazily in the window's overlay.

**Commands.** `setLexer` (the highlighter and plug-ins follow; a new language id reopens the services), `addService`, `removeService`, `setUri` (reopens), `triggerCompletion`, `triggerSignatureHelp`, `goToDefinition([at])`, `formatDocument`, `nextDiagnostic(forward)`. `addService`, `removeService`, `setUri` and `setLexer` are commands, not setters: a service publishing from `open` makes them emit `diagnosticsChanged`. Queries: `diagnostics()`, `diagnosticsAt(p)`, `completionOpen()`, `completionLabels()`, `hoverOpen()`, `signatureOpen()`, `documentInfo()`, `highlighter()`, `textEdit()`. Signals: `definitionRequested(location)` (a definition in another document: the host opens it), `definitionsFound(locations)` (every location of an answer, this document's first), `diagnosticsChanged`.

**Keys** (its plug-in, while the TextEdit is focused):

| Key | Does |
|---|---|
| Primary+Space | completion (Invoked; the list shows on an empty prefix, in strings and comments too) |
| Primary+Shift+Space | signature help |
| F12, Primary+click on an identifier, "Go to Definition" in the TextEdit's menu | go-to-definition |
| Shift+Alt+F | format the document |
| F8, Shift+F8 | next and previous diagnostic (caret to its start, revealed, its messages in the hover card) |
| Up/Down, PageUp/PageDown, Enter, Tab, Escape (list open) | move the highlight (by `kCompletionRows - 1`, 9), accept, close |
| Tab, Shift+Tab (snippet session) | the next and previous stop |
| Escape | closes one thing per press: the completion list, then the hover card, the signature hint, the snippet session, then the TextEdit's own |

Each key whose feature no service offers is left to the host.

**The document.** On `setText` or `setDocument` (seen through the document's identity and revision and `spanGeneration()` in every handler and call) every service is closed and opened again with a new `DocumentInfo` (same uri), the diagnostics are dropped, pending replies go stale and the popups close. When the editor sees it inside the document's `reset` or `changed` (`setText`, a change to a document it no longer shows), it does there only what runs no host code: it follows the new document (`documentInfo()` is the new one), drops the diagnostics, closes the popups, ends the sessions, makes every pending reply stale and closes every sink. The services' `close` and `open`, the on-stale callbacks and `diagnosticsChanged` run after the edit call (a job posted to the Context, or the editor's next call or handler, which runs an owed reopen before anything else, so no request reaches a service still open on the old `DocumentInfo`). A throwing service or handler there never hides the reset from the other listeners (a second view of the document, the Highlighter, the plug-ins, the host). Every service is told even when one throws; the first exception propagates (from `Context::update` or that call) once the editor follows the new document.

**Diagnostics UI.** The union of every service's diagnostics is shown as Squiggle decorations of class `error`, `warning`, `info` or `hint`, with the tooltip `message (source code)`, and per line a gutter marker of the line's most severe diagnostic by start line (`error`, `warning` or `info`; hints get none) whose tooltip is the line's messages joined by `"\n"`. They follow edits as decorations do (an insertion at either end stays outside, deleting the whole range leaves it empty at the cut). The editor maps its own records (the layer cannot tell services apart), and at the end of each edit call sets again only the markers of the lines its changes left (TextEdit moves every other line's marker as the records move).

**Completion rules.**

- Typing an identifier character outside a session asks every completion service (`Invoked`); a character of a service's `completionTriggers` asks those services (`Character`) on an empty prefix after it, and the first identifier character typed there asks the others. Typing inside a string or comment (the highlighter's spans) asks nothing; Primary+Space still does. Completion never opens in read-only mode.
- Typing in the same word filters locally; only a service whose last answer was `incomplete` is asked again. A late answer (after more typing in the same word) is used, filtered by the current prefix, and keeps the highlighted item.
- Matching is fuzzy from a word start: the prefix's first character must match (ignoring case) at a word start of the item's `filterText` (else `label`): its start, after a non-alphanumeric such as `_` or `.`, or a camelCase hump; the rest in order after it. Order: exact-case prefix, prefix, contiguous from a word start or every character at a word start, other; then `sortText` (else label), then label. No match hides the list; the session goes on.
- The list (a dismissible `Popup` tagged `code-completion`, at least 240 wide, at most `kCompletionRows` rows, with a `code-completion-detail` Label showing the highlighted item's detail) opens at the word's start, on the side of the word with more room, so it never covers the word's line.
- Accept (Enter, Tab, a double click: an input event through `runAsInputEvent`) replaces the typed prefix at the primary caret, or the item's `range` when it contains the caret's word on its line (clamped), together with its `additionalEdits` (those clashing with a replaced range dropped). At every other caret its selection is replaced, or the bytes before it when they equal the primary's typed prefix; otherwise the text after the prefix is inserted. It is one `applyEdits(..., EditMerge::Typing)`: one undo step with the typing. An answer asked at an older revision keeps no range and no additional edits.
- Before a key or double click acts on the list, the session is checked against the primary caret, so a caret moved by code closes it and the key goes to the TextEdit. The session ends on Escape, a press outside, the caret leaving the word or a non-empty selection, a non-identifier character, Backspace past an empty prefix, undo and redo, blur, the word scrolled out of view, a document replacement, a newer request and a request that throws; its pending replies go stale.
- Completion reads at most a 256-byte window before the caret per keystroke (`Stats::completionBytesRead`), never the whole line.

**Snippets** (an accepted item with `snippet = true`; grammar in section 8). The expansion goes in at every caret in the accept's undo step; each line after the first starts with the caret line's blanks, and the snippet's own leading tabs become the indent unit. When it has stops above 0 a session starts: every copy's lowest stop is selected (a mirror's every occurrence too, so typing edits them together), and the stops other than `$0` show as Box decorations of class `snippet`. Tab selects the next stop number at every copy, Shift+Tab the previous; Tab past the last selects `$0` (each copy's end when there is none) and ends the session; with the completion list open, Tab is the list's. Entering a choice stop opens the completion list with its options; accepting one replaces the stop's text at every copy. The session keeps its own stop ranges through edits (typing at an edge of the active stop grows it), survives edits elsewhere (another view, a host or service edit, an accept's additional edits), and ends on Escape, Tab past the last stop, a selection outside every stop, undo and redo, a document replacement or a new snippet. A snippet keeps at most `kMaxSnippetStops` (1024) stops (later ones are plain text), and mapping and Tab cost O(stops + changes).

**Hover.** When the pointer rests on the text (`hoverRested`) every hover service is asked; the card (a `Popup` tagged `code-hover`, not dismissible, at most `kCardMaxWidth` 480 by `kCardMaxHeight` 320, taller content scrolling inside it) shows at once the messages of the diagnostics there (`code-hover-diagnostic` Labels), then each answer's text in priority order (a code-only answer in a `code-hover-code` Label, in the code font). It opens below the hovered word, or above when the caret is on a later line, so it never covers the hovered line; an empty card does not open. Its range is the first answer's `HoverInfo::range`, else the hovered identifier. After the hover ends the card follows the pointer (`TextEdit::pointerMoved`): while it moves inside the range the card stays, and a new rest there keeps it and asks nothing (with no rest, it closes `kHoverSeconds` + `kHoverCloseSeconds` after the last move); as soon as the pointer moves off the range, off the text or out of the TextEdit, the round's pending replies go stale and the card closes `kHoverCloseSeconds` (0.3 s) later, unless the pointer reaches the card first (then `kHoverCloseSeconds` after it leaves the card). It closes at once on a key, typing, a scroll, blur or a document replacement. No hover is asked while the completion list is open.

**Signature help.** A character of a service's `signatureTriggers` (outside strings and comments) or Primary+Shift+Space starts a session on the caret's line. The hint (a `Popup` tagged `code-signature` above the caret: the signature as running text with the active parameter in a Label tagged `active-parameter`, then the signature's and the parameter's documentation in `code-signature-doc` Labels) sizes to its text up to the window's width, wrapping. While it runs every edit asks again, and so does a caret move across `,`, `(` or `)`; Enter inside a multi-line call moves the session to the new line; `)` hides the hint until an answer shows it again. It ends on an all-empty answer, Escape, a caret move to another line, blur and a document replacement.

**Go-to-definition.** F12, Primary+click with an identifier under the pointer (consumed only while a service offers definitions) and the context menu item ask every definition service. The highest-priority non-empty answer is used: `definitionsFound` gets every location (this document's first, a `Utf16` one of this document converted to bytes with `TextDocument::fromUtf16`); the first location in this document's uri is selected and revealed as input; otherwise `definitionRequested` gets the first one, as the service gave it: when its `columns` is `ColumnUnits::Utf16`, the host converts the range with `fromUtf16` once it has the document (`doc.fromUtf16(r.start.line, r.start.column)`). The replies go stale when the selections or the document change first.

**Formatting.** `formatDocument` (Shift+Alt+F) asks the highest-priority formatting service. Its edits are reduced to the lines they change (more than 1000 edits are first joined into one replacement of the range they span) and applied as input in one `applyEdits` (one undo step, `EditMerge::Never`) with the selections mapped through them, when the document is still at the request's revision; a stale reply or one with overlapping edits is dropped (`Stats::formatDropped`).

**Lifetime.** On `TextEdit::destroyed` the editor closes every service's document and goes inert (every command false, every query empty). Its destructor, while the TextEdit is alive, removes its plug-ins, decorations, fold regions, gutter column and popups and closes the documents. Pending replies go stale either way.

**Stats** (`stats()`, `resetStats()`): `requests`, `staleReplies`, `completionItemsScored`, `completionItemsDropped`, `formatDropped`, `completionBytesRead`, `snippetStopsVisited`, `diagnosticsPushed` (each diagnostic once per publish that changed the union), `markersSet` (gutter markers set or cleared one by one) and `foldLinesScanned` (the lines the fold refreshes read).

## 8. Snippets

`parseSnippet(source)` expands LSP's snippet syntax into a `Snippet` (`text`, and `stops` of `number`, `begin`, `end`, sorted by begin), in O(source size):

| Syntax | Means |
|---|---|
| `$1`, `${1}` | a tab stop (0 to 999; `$0` is the final caret) |
| `${1:text}` | a placeholder; it may hold other stops, nested at most `kMaxSnippetDepth` (8) deep |
| `${1\|a,b,c\|}` | a choice (the first is inserted; entering the stop lists them) |
| `$1` again elsewhere | a mirror of stop 1's placeholder text (copies total at most `kMaxSnippetMirrorBytes`, 64 KiB, beyond the source), edited together; a mirror of a placeholder holding stops holds copies of them |
| `${1/re/fmt/opts}` | a transform: taken as the plain mirror `$1` |
| `$name`, `${name}`, `${name:default}` | a variable: its default, else nothing (`TM_SELECTED_TEXT` and every other variable are empty) |
| `\$`, `\}`, `\\` (and `\,`, `\|` in a choice) | the character |

Anything malformed is literal text, and a snippet keeps at most `kMaxSnippetStops` (1024) stops.

## 9. Theming

**Syntax colours.** The built-in themes style the eleven classes, dark / light:

| Class | Dark | Light | Theme-file token |
|---|---|---|---|
| `keyword`, `constant` | #569CD6 | #0000FF | `$syntax-keyword`, `$syntax-constant` |
| `type` | #4EC9B0 | #247A93 | `$syntax-type` |
| `builtin`, `function`, `decorator` | #DCDCAA | #795E26 | `$syntax-builtin`, `$syntax-function`, `$syntax-decorator` |
| `number` | #B5CEA8 | #098155 | `$syntax-number` |
| `string` | #CE9178 | #A31515 | `$syntax-string` |
| `escape` | #D7BA7D | #E40000 | `$syntax-escape` |
| `comment` | #6A9955 | #008000 | `$syntax-comment` |
| `preprocessor` | #C586C0 | #AF00DB | `$syntax-preprocessor` |

Every class is at least 4.5:1 against the code TextEdit's background in the built-in dark and light themes (a code test checks it). In a theme file, `TextSpan.<class> { color: ... }` restyles a class (the example themes set the `syntax-*` custom tokens and `widgets.wbtheme` reads them); a host lexer's own classes get rules the same way, and `TextEdit::setSpanStyle` overrides one in code. The rest of the module's look:

| Selector | Built-in rule | What |
|---|---|---|
| `TextEdit.code` | `font-family: "JetBrains Mono"` | the code font, on every TextEdit tagged `code` (CodeEditor's default tag) |
| `Label.code-hover-code` | `font-family: "JetBrains Mono"` | a code-only hover answer |
| `TextDecoration.snippet` | 1-unit border `alpha($primary, 40%)`, `$radius-sm` | a snippet's tab stops (Box) |
| `TextDecoration.error`, `.warning`, `.info`, `.hint`; `GutterMarker.error`, `.warning`, `.info` | (2e-2's) | diagnostics |
| `Label.active-parameter` | `$primary`, `"Inter SemiBold"` | the signature hint's current argument |
| `Label.code-signature-doc` | `$text-muted` | the signature's and parameter's documentation |
| `Popup.code-completion`, `Label.code-completion-detail`, `Popup.code-hover`, `Label.code-hover-diagnostic`, `Popup.code-signature` | none (they look like any popup and label) | the tags a theme can target |

**The code font.** `widgetbox::code` embeds JetBrains Mono Regular 2.304 (SIL Open Font License 1.1, `third_party/jetbrains-mono/OFL.txt`, installed as `share/doc/WidgetBox/JetBrainsMono-OFL.txt`) whenever `widgetbox::text` is built. `CodeEditor` registers it (`installCodeFont(ctx)`) when the Context's font provider is a `wb::text::FontSystem` without that family, so a code TextEdit works out of the box; a Highlighter alone does not, so call `wb::code::installCodeFont(ctx)` yourself if you use one without a CodeEditor. Its `calt` ligatures shape through HarfBuzz; caret stops split a ligature evenly, so editing is unaffected. Without `widgetbox::text`, or with another font provider (`MonoTestFont`, a host's), the family falls back to the default face. To use another monospace font, load it and point the rule at it:

```wbtheme
@font "Fira Code" "fonts/FiraCode-Regular.ttf";
TextEdit.code { font-family: "Fira Code" }
Label.code-hover-code { font-family: "Fira Code" }
```

or in code, `fonts.addFont("Fira Code", bytes)` on the `FontSystem` and `theme->rule({"TextEdit", "code"}, {.fontFamily = "Fira Code"})`. A `CodeOptions::tag` of your own (or a TextEdit already tagged) picks a different rule.

## 10. Mobile

Everything in 2f-1 runs on Android and iOS: the lexers, the Highlighter, the plug-ins, the services and their popups, and the embedded font. The mobile smoke app highlights a line of Lua and logs `WB_SMOKE code-ready` once a frame painted its keyword span, which the Android and iOS smoke scripts wait for. Touch reaches TextEdit's own gestures (2e-1); the module's keys (Primary+Space, F12, Tab through snippet stops) need a keyboard, and the completion list's rows take taps. The LSP client (2f-2) is desktop-only: phones have no language servers to launch.

## 11. Budgets

Counted, never timed (`tests/code/test_code_editor_perf.cpp`), on a 10 000-line C++ file with a CodeEditor with every option on, a service offering every feature and answering from inside each request, and 2 000 published diagnostics:

- A keystroke lays out at most one line, makes at most two font-provider calls (the typed line's segment and caret stops, as 2e-2's budget), lexes one line, scores at most the answer's items, maps only the decorations that may meet its line, and sets at most one gutter marker.
- With the completion list open and narrowing on every key, the same, plus the list's rows in view.
- A service that never replies (to completion, signature help and hover, the pointer resting on the line now and then) leaves every per-keystroke counter equal to a run without it: requests are made, nothing waits, and superseded and ended ones go stale.
- A fold refresh after a one-character edit in a 100 000-line file reads the edited top-level block and the lines bounding it, not the document.
- A publish of 2 000 diagnostics pushes each once, sets at most one marker per line, and maps nothing; publishing the same list again does nothing.

## 12. Limits

- The line being composed by an IME is drawn plain and underlined (as TextField draws it, which reads as the IME's own feedback); the highlighter colours it again at the commit.
- No semantic tokens, server folding ranges, code actions and quick fixes, rename, references, document symbols, inlay hints or code lens (the hooks exist: a higher-priority span layer, `setFoldRegions`; a later stage or the host).
- No built-in formatter per language (formatting is a service's), no user snippet library (a service returns snippet items), no highlighting inside hover cards beyond one code-only Label in the code font.
- Unicode identifiers: every byte from 0x80 is an identifier byte; no Unicode identifier classes.
- Python's `match` subject split across lines reads as an identifier; lines below an off-screen state change converge over idle updates (section 3).
- No hook reports a caret moved by code: a completion session sees it at the next key, layout that moves the view, input or answer.
