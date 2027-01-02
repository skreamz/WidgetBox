# The code module (`widgetbox::code`)

`widgetbox::code` is an optional library that turns a `TextEdit` into a code editor: syntax highlighting with hand-written incremental lexers for Lua, Python, C++ and C#, auto-indent, bracket and quote pairing and line commands, and a language-service interface through which the host adds completion (with snippets), diagnostics, hover cards, signature help, go-to-definition and formatting. Apart from the phone keyboard's defaults, it is built from TextEdit's public hooks alone (the [TextEdit guide](text-edit.md), sections 8 to 15), so everything here is something a host could have written; the toolkit is complete without it. An LSP client plugs a language server (clangd, Pyright, lua-language-server, csharp-ls, OmniSharp) into the same interface (section 13).

```cpp
#include <widgetbox/code.hpp>

auto& edit = panel.add<wb::TextEdit>(source);
wb::code::CodeEditor code(edit, {.uri = "file:///game/main.lua", .lexer = wb::code::lexerForPath("main.lua")});
code.addService(std::make_shared<MyEngineApi>(ctx));  // a wb::code::LanguageService of the host's
```

The `widgetbox_editor_shell` example's Script panel is a Lua editor with a host service for a game's `Engine` API (section 6 walks through it), the `widgetbox_theme_switcher` example colours a C++ sample from its theme files, and the mobile smoke app highlights a line of Lua on the phone. With `WB_SHELL_LSP` naming a server program (and `WB_SHELL_LSP_ARGS` its options), the shell's Script panel also talks to that language server, shows its state in the status line and offers "Restart Language Server" in its context menu; the `example_editor_shell_lsp_smoke` test drives it with the fake server.

## 1. The module and its target

- **Target.** `option(WIDGETBOX_CODE ... ON)` builds `widgetbox_code` (alias `widgetbox::code`, a static library like the rest) from `src/code/`. It links `widgetbox::core`, and `widgetbox::text` when that is built (for the embedded code font, section 9); it never links SDL. Its sources include only `widgetbox/...` public headers: no `src/core` path. The CI job `nocode` builds the toolkit with `-DWIDGETBOX_CODE=OFF` (every core, text and SDL test, the examples and the mobile smoke app pass without it) and the module with `-DWIDGETBOX_TEXT=OFF` (no embedded font) through the install check.
- **Headers.** `<widgetbox/code.hpp>` includes `code/lexer.hpp`, `highlighter.hpp`, `editing.hpp`, `language_service.hpp`, `snippet.hpp`, `code_editor.hpp`, `code_font.hpp`, `json.hpp` and `uri.hpp`, and with the LSP client built (`WB_CODE_HAS_LSP`) `lsp_client.hpp` and `lsp_servers.hpp` (`lsp_transport.hpp` comes with them). `<widgetbox/widgetbox.hpp>` does not. Namespace `wb::code`.
- **The LSP client** (section 13): `option(WIDGETBOX_CODE_LSP ... ON)`, forced OFF on Android and iOS, adds it to the same target and sets the public definition `WB_CODE_HAS_LSP` to 1 or 0; with it, `widgetbox_code` links `Threads::Threads` publicly.
- **Install.** The package component `code`: `find_package(WidgetBox CONFIG REQUIRED COMPONENTS sdl3 code)` then `target_link_libraries(app PRIVATE widgetbox::code)`. It depends on `core`, and on `text` when it was built with the font.
- **Windows.** A language server is a console program: started by a GUI-subsystem app (`wb_add_app`'s default) launched from Explorer it opens a console window of its own. Build the app with `CONSOLE` to avoid it ([packaging](packaging.md), section 5).
- **Threads.** Everything outside the LSP client runs on the UI thread. A service that works on another thread posts its answer to the UI thread before calling the `Reply`, as the LSP client does: one I/O thread per server, everything else on the UI thread (section 13).
- **Nothing in layout or paint.** All module code runs from plug-in hooks, document and TextEdit signals, and Context timers, and every public mutator that can reach widgets holds a `Context::DispatchGuard`. Host code (lexers, services, signal handlers) may throw, re-enter, or destroy the editor or the TextEdit; the module checks it is still alive after every call into host code, and an exception propagates with its state consistent.

Core grew a few calls for the module, usable by any host that pushes data into a TextEdit: `TextChange::remaining` (the changes still to come in the same `applyEdits`, undo or redo, so a handler batches per edit call), `TextEdit::spanGeneration()` (changes whenever the TextEdit drops every span: `setDocument`, even back to a document shown before, and the document's reset), `TextEdit::runAsInputEvent(fn)` (runs host code as an input event: `edited` is owed once, the caret revealed, the plug-ins' edit-joining rules apply) `TextEdit::spanMemoryBytes()` (the span layers' storage) and `TextEdit::pointerMoved` (the cluster under a hovering pointer as it changes, so the hover card follows the pointer between rests). `wb::text::FontSystem` gained `hasFamily`.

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

**`AutoIndentPlugin`.** Enter inserts `"\n"` and the line's indent, one unit more when `indentChange` of the text before the caret is positive, one less when negative. Between a bracket pair (`{|}`) the closer goes to its own line at the line's indent with the caret on an indented line between. C and C# Enter after an unclosed `(` indents one unit. Enter inside a string never splits a `{}` pair (the closer stays where it is). Whitespace Enter left on a line that stays blank is removed once no caret is on it. The unit is the TextEdit's (`'\t'`, or `indentWidth()` spaces after `setIndentUsingSpaces`); an indent of mixed blanks is rebuilt in the unit's style. **Electric dedent** removes one unit, once per line, never inside a string or comment, and only from a line deeper than where it belongs (the previous non-blank line's indent when that line opens a block or starts with a compound keyword, else one unit left of it): at once for a typed closing bracket on a line of only whitespace, and for a keyword (Lua `end`/`else`/`elseif`/`until`, Python `else`/`elif`/`except`/`finally`) when the next typed character is not an identifier byte, or on Enter (Python also on `:`). So `elsewhere` and `endpoint` keep their indent. After `TextEdit::setEnterSubmits(true)` plain Enter sends the text, and Shift+Enter does what Enter does here.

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

**Data.** `Diagnostic` (`range`, `severity` `Error`/`Warning`/`Information`/`Hint`, `message`, `source`, `code`), `CompletionItem` (`label`, `detail`, `documentation`, `filterText`, `sortText`, `insertText` (empty: the label), `snippet`, `range` (nullopt: the word before the caret), `additionalEdits`, `kind` in LSP's numbering), `CompletionResult` (`items`, `incomplete`), `HoverInfo` (plain `text`; a non-empty `language` makes it a code-only hover; `range`; `codeParts`: the byte ranges of the code in a text that also has prose), `SignatureHelpInfo` (`signatures` of `label`, `documentation` and `parameters` as byte ranges in the label, and `documentationCode`, as `codeParts`; `activeSignature`, `activeParameter`), `Location` (`uri`, `range`, and `columns`: `ColumnUnits::Utf8Bytes`, the default, as every range here, or `ColumnUnits::Utf16` for a range in another document the service could not convert, such as an LSP server's position in a file the client has not loaded), `DocumentInfo` (`uri`, `languageId`, the shared `document`, `tabSize`, `insertSpaces`; a new one for every document opened, so a service may key its state by its address), `TriggerKind` (`Invoked`, `Character`, `Incomplete`).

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
    std::string_view name() const override { return "engine-api"; }
    unsigned features() const override {
        return wb::code::FeatureCompletion | wb::code::FeatureHover | wb::code::FeatureSignatureHelp |
               wb::code::FeatureDefinition | wb::code::FeatureDiagnostics;
    }
    std::string completionTriggers(const wb::code::DocumentInfo&) const override { return "."; }
```

1. **Open and close.** `open` keeps the `DocumentInfo` and the sink, connects to the document's `changed` (a `ScopedConnection`) to start a 0.3 s `wb::Timer` that publishes again (each change starts it again, so it fires 0.3 s after the last one), and publishes once. `close` stops the timer, disconnects and forgets the sink: the sink is valid only until `close` returns.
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

Its lifetime: the service is a `shared_ptr` the editor also holds; it is destroyed before the Context (its `wb::Timer` member, declared last, stops when destroyed, before the state `publish` reads), and the `CodeEditor` before the TextEdit's window, all as locals of `main` declared after the `App`.

## 7. `CodeEditor`

`CodeEditor(TextEdit&, CodeOptions)` composes everything above on one TextEdit. It is a helper the host owns, not a widget; one per TextEdit (a second throws `std::invalid_argument` and changes nothing; the TextEdit is free again once its editor is destroyed).

**Options** (`CodeOptions`): `uri`, `languageId` (empty: the lexer's `name()`), `lexer`, `tag` (`"code"`, set only when the TextEdit has no tag), and the switches `autoIndent`, `pairing`, `lineCommands`, `lineNumbers`, `indentFolding`, `diagnosticsGutter` (all on).

**What it sets up.** A Highlighter on `"syntax"` (while there is a lexer), the editing plug-ins the options enable, a plug-in of its own (priority 100: completion and the cards' keys, Primary+click, F8) and the snippet session's (90), a `"snippet"` decoration layer (20), a `"diagnostics"` decoration layer (10) and gutter column one line height wide (re-added at the new height when the line height changes), line numbers, folding by indentation (`indentFoldRegions(document, tabWidth())` at attach and `kFoldRefreshSeconds`, 0.3 s, after the last change; a refresh rescans only the top-level blocks the changes touched, from the last line without indentation before them to the first one after them, and the whole document only after a reset, a replacement or a tab width change: `Stats::foldLinesScanned`), the tag, and the code font (registered at construction, or at the first `visibleLinesChanged`). Its three popups (the completion list, the hover card, the signature hint) are created lazily in the window's overlay.

**Direction.** The editor gives its TextEdit a left-to-right layout, with the gutter at the left (`setLayoutDirection(LeftToRight)`), makes its text read from the left (`setTextDirection(LeftToRight)`) and shows Unicode's invisible direction marks as boxes without obeying them (`setDirectionMarksShown(true)`), so code reads as the compiler reads it, whatever is hidden in it ("Trojan Source"). Set any of them on the TextEdit after making the editor for something else. In the hover card, the signature hint, the completion list and the diagnostics' messages a mark is written out as `[U+202E]`. There signatures, completion items, code-only hovers and the lines of `codeParts` read from the left too, and prose as its own letters do. An accepted completion inserts its text unchanged. A list of your own that shows code or paths calls `ViewItem::setTextDirection(LeftToRight)` where it binds an item.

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
| `keyword`, `constant` | \#569CD6 | \#0000FF | `$syntax-keyword`, `$syntax-constant` |
| `type` | \#4EC9B0 | \#247A93 | `$syntax-type` |
| `builtin`, `function`, `decorator` | \#DCDCAA | \#795E26 | `$syntax-builtin`, `$syntax-function`, `$syntax-decorator` |
| `number` | \#B5CEA8 | \#098155 | `$syntax-number` |
| `string` | \#CE9178 | \#A31515 | `$syntax-string` |
| `escape` | \#D7BA7D | \#E40000 | `$syntax-escape` |
| `comment` | \#6A9955 | \#008000 | `$syntax-comment` |
| `preprocessor` | \#C586C0 | \#AF00DB | `$syntax-preprocessor` |

Every class is at least 4.5:1 against the code TextEdit's background in the built-in dark and light themes (a code test checks it). In a theme file, `TextSpan.<class> { color: ... }` restyles a class (the example themes set the `syntax-*` custom tokens and `widgets.wbtheme` reads them); a host lexer's own classes get rules the same way, and `TextEdit::setSpanStyle` overrides one in code. The rest of the module's look:

| Selector | Built-in rule | What |
|---|---|---|
| `TextEdit.code` | `font-family: "JetBrains Mono"` | the code font, on every TextEdit tagged `code` (CodeEditor's default tag) |
| `Label.code-hover-code` | `font-family: "JetBrains Mono"` | a code-only hover answer |
| `TextDecoration.snippet` | 1-unit border `alpha($primary, 40%)`, `$radius-sm` | a snippet's tab stops (Box) |
| `TextDecoration.error`, `.warning`, `.info`, `.hint`; `GutterMarker.error`, `.warning`, `.info` | (TextEdit's) | diagnostics |
| `Label.active-parameter` | `$primary`, `font-weight: 600` | the signature hint's current argument |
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

Everything outside the LSP client runs on Android and iOS: the lexers, the Highlighter, the plug-ins, the services and their popups, and the embedded font. The mobile smoke app highlights a line of Lua and logs `WB_SMOKE code-ready` once a frame painted its keyword span, which the Android and iOS smoke scripts wait for. Touch reaches TextEdit's own gestures; the module's keys (Primary+Space, F12, Tab through snippet stops) need a keyboard, and the completion list's rows take taps. A `CodeEditor` turns autocorrect and capitals off for the on-screen keyboard. For a keyboard that corrects, call `setAutocorrect` or `setCapitalization` on the `TextEdit` before you make the editor, or after. The LSP client is desktop-only: phones have no language servers to launch, so it is not built there (`WB_CODE_HAS_LSP` is 0; section 13, "Mobile").

## 11. Budgets

Counted, never timed (`tests/code/test_code_editor_perf.cpp`), on a 10 000-line C++ file with a CodeEditor with every option on, a service offering every feature and answering from inside each request, and 2 000 published diagnostics:

- A keystroke lays out at most one line, makes at most two font-provider calls (the typed line's segment and caret stops, as TextEdit's budget), lexes one line, scores at most the answer's items, maps only the decorations that may meet its line, and sets at most one gutter marker.
- With the completion list open and narrowing on every key, the same, plus the list's rows in view.
- A service that never replies (to completion, signature help and hover, the pointer resting on the line now and then) leaves every per-keystroke counter equal to a run without it: requests are made, nothing waits, and superseded and ended ones go stale.
- A fold refresh after a one-character edit in a 100 000-line file reads the edited top-level block and the lines bounding it, not the document.
- A publish of 2 000 diagnostics pushes each once, sets at most one marker per line, and maps nothing; publishing the same list again does nothing.

## 12. Limits

- The line being composed by an IME is drawn plain and underlined (as TextField draws it, which reads as the IME's own feedback); the highlighter colours it again at the commit.
- No semantic tokens, server folding ranges, code actions and quick fixes, rename, references, document symbols, inlay hints or code lens (the hooks exist: a higher-priority span layer, `setFoldRegions`; a host can add them).
- No built-in formatter per language (formatting is a service's), no user snippet library (a service returns snippet items), no highlighting inside hover cards beyond one code-only Label in the code font.
- Unicode identifiers: every byte from 0x80 is an identifier byte; no Unicode identifier classes.
- Python's `match` subject split across lines reads as an identifier; lines below an off-screen state change converge over idle updates (section 3).
- No hook reports a caret moved by code: a completion session sees it at the next key, layout that moves the view, input or answer.

## 13. Language servers

The LSP client is `wb::code::LspClient` (`<widgetbox/code/lsp_client.hpp>`, with the presets in `lsp_servers.hpp`; `<widgetbox/code.hpp>` includes both when the client is built). It is a `LanguageService`: it starts a language server as a child process, talks JSON-RPC to it over its standard input and output on a background thread, and answers the editor's requests with the server's completion, hover, signature help, definitions, formatting and diagnostics. Everything in sections 5 and 7 applies to it as to a host service. It is built with `option(WIDGETBOX_CODE_LSP ... ON)` (`WB_CODE_HAS_LSP` is 1, a public definition), links `Threads::Threads` publicly (the installed package finds `Threads` for it), and makes no OS call: child processes come from a `wb::ProcessLauncher` (core's `<widgetbox/process.hpp>`, an interface; `wb::sdl3::ProcessLauncher` implements it).

### Starting a client

```cpp
#include <widgetbox/app.hpp>
#include <widgetbox/code.hpp>

wb::App app{"Script editor"};
wb::Context& ctx = app.context();
// ... a window with a TextEdit `edit` ...
const std::string root = "/home/me/game";  // the workspace root: an absolute path, or empty
wb::code::CodeEditor code(edit, {.uri = wb::code::pathToUri(root + "/main.lua"), .lexer = wb::code::luaLexer()});

std::shared_ptr<wb::code::LspClient> lua =
    wb::code::LspClient::start(ctx, *app.processLauncher(), wb::code::luaLanguageServer(root));
lua->onStateChanged([raw = lua.get()](wb::code::LspState s) {
    if (s == wb::code::LspState::Failed) std::fprintf(stderr, "%s\n", raw->failure().c_str());
});
code.addService(lua);  // the editor shares ownership; see "Lifetime" below
```

- **`start(ctx, launcher, config)`** launches `ProcessSpec{config.command, workingDirectory = config.rootPath, config.environment, captureStderr = true}` and sends `initialize`. `command[0]` is the program, looked up on `PATH`; `environment` holds `NAME=value` entries added to the inherited environment; `settings` answers the server's `workspace/configuration` requests (by each item's dot-path section); `initializationOptions` goes into `initialize`. The launcher is used only inside the call (the child it returns is owned by the client), so a stack `wb::sdl3::ProcessLauncher` works too. `App::processLauncher()` returns the App's one launcher.
- **An embedded SDL host** (no `wb::App`) constructs a `wb::sdl3::ProcessLauncher` itself ([embedding guide](embedding-sdl3.md), section 10). **A host without SDL** implements `wb::ProcessLauncher` and `wb::ChildProcess` (non-blocking reads and writes, `closeInput`, `kill`, `exitCode`; the contract is in `process.hpp`), or skips processes and passes any `LspTransport` to `start(ctx, std::move(transport), config)` (below).
- **`start` never throws for server trouble.** A program that cannot be launched gives a client that is already `Failed` when `start` returns (`failure()` is `could not start '<program>': <the launcher's message>`), with no thread started; its `stateChanged(Failed)` follows from the next update, so a host can keep one code path for failures.
- **Signals.** `stateChanged` is emitted for every state in order, from posted jobs (never from inside `start`, `shutdown` or any other call): `Starting` (from the update after `start`), then `Running` when `initialize` was answered, then `Stopping`/`Stopped` or `Failed`. `messageShown(type, text)` carries `window/showMessage` and `window/showMessageRequest` (`type` is an `LspMessageType`: `Error`, `Warning`, `Info`, `Log` or `Debug`, LSP's numbering; a missing or unknown type is `Log`; a request is answered `null`), `logged(type, text)` carries `window/logMessage`. A handler may throw (it leaves through `Context::update`) and may destroy the client.
- **Queries.** `state()`, `failure()`, `errorOutput()` (the last 64 KiB of the server's stderr), `serverCapabilities()` (the `initialize` result's capabilities; null until Running), `positionEncoding()` (`"utf-16"` or `"utf-8"`, as negotiated), `stats()` (an `LspStats` snapshot by value: messages sent and received, malformed, dropped, coalesced, truncated, cancelled, late answers, unknown ids, stale diagnostics, drain jobs, completion items converted, sync units scanned).

### Presets and installing servers

The user installs the language servers; WidgetBox launches them and talks to them. The presets only name a server, its command, its language ids and (Pyright) its settings:

| Preset | Command | Language ids |
|---|---|---|
| `clangdServer(root)` | `clangd` | `c`, `cpp` |
| `pyrightServer(root)` | `pyright-langserver --stdio` (settings `{"python": {"analysis": {"autoSearchPaths": true}}}`) | `python` |
| `luaLanguageServer(root)` | `lua-language-server` | `lua` |
| `csharpLsServer(root)` | `csharp-ls` | `csharp` |
| `omniSharpServer(root)` | `OmniSharp -lsp` | `csharp` |

`serversForLanguage(languageId, root)` returns the presets for a language in the order to try them (C#: csharp-ls, then OmniSharp; empty for a language without one). The host finds out whether a server is installed by starting it:

```cpp
std::shared_ptr<wb::code::LspClient> client;
for (wb::code::LspServerConfig& config : wb::code::serversForLanguage("csharp", root)) {
    client = wb::code::LspClient::start(ctx, *app.processLauncher(), std::move(config));
    if (client->state() != wb::code::LspState::Failed) break;  // launched; initialize is under way
}
```

A preset is a plain `LspServerConfig`: change `command` for a server installed off `PATH`, add `environment` entries, set `initializationOptions` or `settings`.

**Wrapper scripts must `exec` the server.** The client (and `wb::sdl3`'s `ChildProcess`) kills only its direct child, never that child's descendants. A shell script or launcher that forks the real server (`server "$@"`, or a pipeline such as `tee | server | tee`) instead of replacing itself with it (`exec server "$@"`) leaves the real server running, orphaned, whenever the client kills the wrapper (a restart, a failure, the client destroyed). A well-behaved server exits at the end of its input, which the client closes first; one that does not stays orphaned. Shebang scripts that `exec` and the usual launchers are fine.

### Adding it to a CodeEditor

`code.addService(client, priority)` as for any service (section 5): its answers merge with the host's by priority, so a host service for an engine API can sit beside the server. `handles(doc)` matches `config.languageIds` (empty: every document). `features()` is 0 until the server is Running, then what its capabilities offer (diagnostics always while Running); `completionTriggers` and `signatureTriggers` are the server's trigger characters (signature help's retrigger characters included). The editor reads features and triggers at each decision (section 5), so it uses the server as soon as it runs and stops when it stops.

**Definitions in another file.** A definition in the editor's own uri is converted and jumped to by the editor. One in another uri reaches the host through `definitionRequested` with the server's line and column as they came: `Location::columns` is `ColumnUnits::Utf16` for a UTF-16 server (the default), `Utf8Bytes` for one that negotiated UTF-8. The host opens the file and converts the range on that document:

```cpp
code.onDefinitionRequested([&](const wb::code::Location& loc) {
    const std::optional<std::string> path = wb::code::uriToPath(loc.uri);  // nullopt: not a file the host should open
    if (!path) return;
    wb::TextDocument& doc = openInEditor(*path);  // the host's: loads the file into a TextEdit
    wb::TextRange r = loc.range;
    if (loc.columns == wb::code::ColumnUnits::Utf16) {
        r.start = doc.fromUtf16(r.start.line, r.start.column);
        r.end = doc.fromUtf16(r.end.line, r.end.column);
    }
    showRange(doc, doc.clamp(r.start), doc.clamp(r.end));  // the host's
});
```

`uriToPath` treats the server's uri as untrusted: only `file:` uris, nullopt for an invalid escape, an encoded NUL or `/`, an encoded `\` on Windows or in a drive or UNC path, a relative path or invalid UTF-8; `..` segments are kept, so a host that must stay inside a folder checks the path. `pathToUri` names documents and the root (`C:\x` and `//server/share` included). `\` separates only in drive and UNC paths and on Windows; in a POSIX path it is a file-name byte (encoded `%5C`), so such a path round-trips.

### States and failures

| State | Means |
|---|---|
| `Starting` | `initialize` was sent; no features yet |
| `Running` | the server answered; features follow its capabilities |
| `Stopping` | `shutdown()` was called |
| `Stopped` | the server exited after `shutdown()` (final) |
| `Failed` | see `failure()` (final) |

`failure()` names the cause, then `"; stderr: "` and the last non-empty line of the server's stderr when it wrote one: `could not start '<program>': ...`, `server exited with code N` (an exit or crash while not stopping; the last response, publish and stderr written before the exit are still read), `initialize failed: <message>` (an error answer), `initialize timed out` (after `initializeTimeoutSeconds`, 20 s by default; the server is killed), `malformed message header` (a missing, non-numeric, negative, conflicting or overflowing `Content-Length`, or a header block over 8 KiB: the stream cannot be resynchronised), `message over N bytes` (a frame over `maxMessageBytes`), `server stopped reading its input` (our queued output passed twice `maxMessageBytes`), or the text of an exception on the I/O thread (a throwing wake hook, `bad_alloc`).

On a failure the server is killed, and from then on **nothing from the server reaches the host**: no message, log, publish or answer, even one already queued. The requests still in flight are answered **empty**, so an editor round shared with other services ends and uses their answers, and every open document's diagnostics from this client are cleared. Stopping ends the same way: requests in flight are answered empty from the update after `shutdown()`, and at `Stopped` the diagnostics are cleared and nothing more arrives. There is no automatic restart.

**Restarting** is the host's: remove the old client from the editor first, then drop it, then start and add a new one (the editor shell's "Restart Language Server" does this):

```cpp
code.removeService(*client);  // its pending replies go stale (and are cancelled), its diagnostics go
client.reset();               // the destructor stops and reaps the server
client = wb::code::LspClient::start(ctx, *app.processLauncher(), config);
code.addService(client);
```

**Shutting down cleanly.** `shutdown()` sends `shutdown`, then `exit` on its answer or after a 2 s grace, closes the server's input, and kills it 1 s later if it is still running; the state becomes `Stopping` at once (emitted from the next update) and `Stopped` when the server has exited. While `initialize` is still pending it waits for that answer first. Run the loop until `Stopped` or `Failed` before the App goes (the editor shell does, for at most 10 s). Destroying a client without `shutdown()` is also safe; it just skips the polite part.

### Lifetime

- **Destroy the client before its `Context`, or let a `CodeEditor` own it.** A `CodeEditor` releases its services when its TextEdit is destroyed, which `~Context` does while it tears down its windows, before it drops its timers and posted jobs; so a client held only by the editor is safe. Destroying a client after its Context is undefined. With `wb::App`, a client declared after the App (a local of `main`) is destroyed first.
- **The destructor never waits on the server for long.** It stops posting to the Context, sends `exit` if that fits in the pipe now, closes the server's input, kills the server and waits for the I/O thread to finish at most 5 s in all. If the teardown is still blocked (a child the system cannot reap at once), it detaches the I/O thread, which finishes the kill, the reap and the transport's destruction later. The detached thread touches only what it co-owns, never the Context.
- **So a transport can outlive the client, its Context, the launcher and the App.** Every `LspTransport` and `ChildProcess` implementation must stay valid then: own or co-own what `terminate()`, `releaseThreadResources()` and its destructor use, or touch nothing those may have released. `wb::sdl3`'s children do: `wb::App` closes the pipes of every live child right before `SDL_Quit` (afterwards reads report `Closed` and writes `Error`, while kill, reap and destruction still work). A host that calls `SDL_Quit` itself must destroy its children first.

### One document per uri

Several CodeEditors on one `TextDocument` share its uri's `didOpen` and all show the server's diagnostics; `didClose` goes out when the last of them closes it. Two TextEdits with **different** documents under one uri are not both served: the first document opened under the uri is served, and the other editor's open **waits** (`handles()` is still true, since the editor asks only at open), with no sync, no diagnostics, and every request answered empty at once. When the served document's last editor closes it (and does not reopen it at once, as `setText` and `setDocument` on a single editor do), the uri moves to the waiting document: `didClose`, then `didOpen` with its text. So editors that all switch to a new document stay served. Use one `TextDocument` per file.

### Threads

- **One I/O thread per client** (`std::thread`; no thread pool). Only it calls the transport after `start`: it writes our queued messages, reads and frames the server's, parses the JSON, and answers the server's own requests (`workspace/configuration` from `settings`, `workspace/workspaceFolders` from the root, `client/registerCapability` and the like with `null`, anything else with "Method not found"). Every widget, document, `Reply`, signal and public member is the UI thread's; the threads meet only in a bounded outbox (serialised frames), a bounded inbox (parsed messages) and configuration copied before the thread starts.
- **Results are posted.** The I/O thread posts one drain job (`Context::post`) when the inbox becomes non-empty; each job handles at most **64 messages** (`kDrainMessagesPerUpdate`) and posts itself again while more remain, so a flood spreads over updates and one update's work stays bounded. The answer's conversion (positions, completion items, markdown) runs on the UI thread, bounded as "Limits and constants" says.
- **Wake hooks.** A post calls the Context's wake hook on the I/O thread. `wb::App` installs one. An **embedded host whose loop sleeps** (`SDL_WaitEvent`, a blocking OS wait) must install one too, `ctx.setWakeHook(platform.wakeHook())` or its own ([embedding guide](embedding-sdl3.md), section 4), or the server's answers wait for the next input event. The hook must be cheap and thread-safe; one that throws fails the client, not the process.
- **Idle cost.** With no traffic the I/O thread sleeps on a condition variable between polls, backing off from 1 ms to 16 ms; any traffic or new request resets it.
- **Hosts that run `wb::sdl3` children on their own threads** call `ChildProcess::releaseThreadResources()` on that thread before it ends (it finishes the child and frees SDL's per-thread state; the client's I/O thread does this itself). A `ChildProcess` or `LspTransport` that wraps another must forward the call.
- **Processes and signals.** `wb::sdl3`'s first `start()` sets `SIGPIPE` to ignored for the whole process (when it was still the default; a handler the host installed is kept), so a write to a dead server returns an error instead of killing the app; children inherit it. The host must not ignore `SIGCHLD` or reap children it did not start (`waitpid(-1)`), or a server's exit is never seen: `shutdown()` then never reaches `Stopped`, and only the destructor's bounded wait ends the client. Only the direct child is killed (see the wrapper rule above).

### Document sync and stale answers

- **Sync.** Documents are synced as the server asks (`textDocumentSync`): incremental ranges (sync 2), the whole text (sync 1), or nothing (sync 0, which also sends no `didOpen`/`didClose`). The changes of one update go in one `didChange` with the changes in order, on a 0-delay Context timer or before any request for that document, so every request follows the changes it depends on and versions strictly increase per uri (also across a `didClose`/`didOpen` pair). `setText` and a missed change (a revision gap left by an earlier `changed` handler that threw) send the whole text; so does a queue of ranged changes costing more than the document (each change counts its inserted bytes plus 64; the threshold is the document's size, at least 4 KiB and at most a quarter of `maxMessageBytes`).
- **Positions.** The client offers `utf-8` and `utf-16` and uses what the server picks (UTF-16 by default): columns go out through `TextDocument::utf16Column` or as byte columns and come back through `fromUtf16`, or as bytes snapped back to a code point; a position past a line's end or the last line is clamped into the document. Each line is read once per answer, however many positions it holds.
- **Diagnostics** follow the document: each `didChange` records its version's revision, and a `publishDiagnostics` is published with the revision its `version` maps to, so the editor maps it forward through the edits since (squiggles stay right while the user types ahead of the server). A version older than the last 257 is dropped (`LspStats::stale`).
- **Cancellation.** Every request registers `Reply::onStale` to send `$/cancelRequest`, so exactly the requests the editor makes stale are cancelled (superseded, a hover or session that ended, a caret moved before a definition, an edit before formatting, the service removed, the editor gone). An answer to a cancelled or timed-out request is dropped (`lateAnswers`); a request unanswered after `requestTimeoutSeconds` (30 s) is cancelled and answered empty.
- **Answers** reach a `Reply` only while the client is Running and the reply is not stale. Completion items keep their `textEdit` ranges and `additionalTextEdits` only when the document is still at the request's revision; formatting edits for an older revision are dropped. An **error answer** delivers an empty result, so a round shared with other services ends, except to completion and signature help while this client's earlier answer for the document is showing (its list in the current session, its hint on that line): then nothing is delivered and the list or hint stays.
- **Signature help** has no trigger in `Request`, so the client infers LSP's context: a server trigger character just before the position is `TriggerCharacter`; else a retrigger (`ContentChange`, `isRetrigger`) while its last answer for the document showed something on the request's line; else `Invoked`. The client cannot see the hint close, so after Escape a new request on the same line still counts as a retrigger (harmless to servers).
- **Hover and documentation** are made plain from markdown (emphasis, inline code marks, headings and link targets dropped; fenced code kept, its place told in `codeParts` or `documentationCode`, and a hover that is one fence shows as code in its language), in linear time.

### Hostile servers

A server that fails to start, crashes, exits, hangs, ignores `shutdown`, floods, stops reading its input, or writes malformed headers, malformed JSON, invalid UTF-8, unknown or duplicate ids or oversized messages never crashes the app, never blocks the UI thread and never makes one update do unbounded work:

- a body that is not JSON (or not an object, or past the JSON limits below) is skipped and counted `malformed`; invalid UTF-8 in strings becomes U+FFFD;
- a `publishDiagnostics` for a uri already queued replaces the queued one (`coalesced`); past 10 000 queued messages, or queued bodies of twice `maxMessageBytes` (so a UI thread busy elsewhere never lets the inbox hold thousands of large messages), logs, `showMessage`, `$/progress`, telemetry, unknown notifications and publishes for a uri no editor has open are dropped (`dropped`), while responses are never dropped (they are bounded by our own requests);
- a publish of more than 10 000 diagnostics, a completion answer of more than `CodeEditor::kMaxCompletionItems` items, and a signature help answer of more than 100 signatures or 256 parameters in a signature, are cut on the I/O thread (`truncated`; the completion is marked incomplete), so the UI never builds a larger tree;
- a signature's parameter offsets are converted in one sorted sweep over its label, and string parameter labels are searched each from the previous one's end (once one is missing, later ones get no range), so the conversion is linear in the label however the parameters are written;
- at most 64 trigger characters are kept per list (completion; signature help's trigger and retrigger characters together);
- answers to ids never issued are dropped (`unknownIds`), and a second answer to one id is dropped (`lateAnswers`);
- a server that never answers `initialize` fails after its timeout; one that ignores `shutdown` is sent `exit` and then killed; one that stops reading fails the client once our queued output passes its bound, never blocking a write;
- the stderr tail is a 64 KiB ring, however much the server writes.

### Limits and constants

| What | Value | Where |
|---|---|---|
| A message (frame) | 64 MiB (`LspServerConfig::maxMessageBytes`); larger fails the client | |
| Our queued output | twice `maxMessageBytes`; past it, "server stopped reading its input" | |
| A header block | 8 KiB | |
| Read per turn | 64 KiB from stdout and from stderr | |
| The stderr tail | 64 KiB (`errorOutput()`); `failure()` quotes the last line, at most 300 bytes | |
| Messages handled per update | 64 | |
| Queued messages before notifications are dropped | 10 000, or queued bodies of twice `maxMessageBytes` | |
| Diagnostics per publish | 10 000 | |
| Completion items per answer | `CodeEditor::kMaxCompletionItems` (2 000) | `code_editor.hpp` |
| `additionalTextEdits` per completion item | 100 (the rest dropped, counted `truncated`) | |
| Definition locations per answer | 1 000 | |
| Signatures per signature help answer | 100 (the rest dropped, counted `truncated`) | |
| Parameters per signature | 256 (the rest dropped, counted `truncated`) | |
| Trigger characters per list | 64 (later ones ignored) | |
| Diagnostics versions remembered | `DiagnosticSink::kMaxRevisionLag` + 1 (257) | `language_service.hpp` |
| Ranged changes before the whole text is sent | the document's size, at least 4 KiB, at most `maxMessageBytes` / 4 | |
| Timeouts | `initialize` 20 s and other requests 30 s (`LspServerConfig`); `shutdown` grace 2 s, `exit` grace 1 s | |
| The destructor's wait for the I/O thread | 5 s in all, then the thread is detached | |
| The I/O thread's idle poll | 1 ms, doubling to 16 ms | |
| JSON nesting | `JsonLimits::maxDepth` 128 by default, never more than `kMaxJsonDepth` (512) | `json.hpp` |
| JSON values per message | `JsonLimits::maxValues` 2 000 000 (about 40 bytes each) | `json.hpp` |

**JSON** (`<widgetbox/code/json.hpp>`, built with or without the client, usable by hosts): `Json` (null, bool, int64, double, string, array, object in insertion order; reads never throw, a missing key reads as null or the fallback), `parseJson(text, error, limits)` (strict RFC 8259 in O(bytes), locale-independent numbers, the error's byte offset) and `dump()` (compact; `parse(dump(x))` gives `x` back exactly for finite doubles).

### Other transports

The client talks to an `LspTransport` (`<widgetbox/code/lsp_transport.hpp>`): `read` (the server's messages), `readError` (its diagnostic text; `Closed` when there is none), `write`, `closeInput`, `terminate` (force-stop and reap; idempotent), `exitCode` and `releaseThreadResources` (a no-op by default). `stdioTransport(launcher, spec)` is the one built in, a thin adapter over a `ChildProcess`. A **named pipe** or socket transport (Microsoft's Roslyn server talks over one) is another implementation passed to `start(ctx, std::move(transport), config)`:

- every call, the destructor included, is made on the client's I/O thread only, one at a time, after `start`;
- every call is non-blocking (return `NotReady` when nothing can move), except `terminate()`, which may wait for the reap;
- a result may carry bytes together with `Closed` or `Error`: the client consumes the bytes first, and `Error` counts as closed;
- `exitCode()` reports a value once the server is gone (after `terminate()` at the latest);
- it must stay valid if it outlives the client, the Context and the App (see "Lifetime"), and a transport that wraps another must forward `releaseThreadResources()`.

### Out of scope

The named-pipe transport itself (the interface is ready), automatic restarts, multi-root workspaces, `didSave`/`willSave`, file watching (`workspace/didChangeWatchedFiles`), semantic tokens, code actions, rename, references, symbols, inlay hints, progress UI (`$/progress` is ignored), `completionItem/resolve`, range and on-type formatting, pull diagnostics (`textDocument/diagnostic`), and launching servers on phones.

### Mobile

On Android and iOS the client is not built: `WIDGETBOX_CODE_LSP` is forced OFF, `WB_CODE_HAS_LSP` is 0, and including `lsp_client.hpp` or `lsp_servers.hpp` is an `#error` naming the option (guard LSP code with `#if WB_CODE_HAS_LSP`). JSON and URIs are still built, and `wb::sdl3::ProcessLauncher::supported()` is false there. Phones have no language servers to launch; a host service (section 6) gives completion and diagnostics there.

### Tests without a server

The library's tests never need a language server: an in-process fake server over an in-memory transport, and `widgetbox_fake_lsp`, a test executable speaking LSP over stdio for the end-to-end runs through real child processes. The opt-in `WB_TEST_REAL_LSP=1 build-clang/tests/widgetbox_code_sdl3_tests -sf="*test_real_servers.cpp"` tries each preset that is installed (clangd answered completion on the development machine; the others report "could not start").
