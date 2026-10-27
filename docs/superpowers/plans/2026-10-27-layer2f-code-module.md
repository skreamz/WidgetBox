# WidgetBox Layer 2f-1: The Code Module `widgetbox::code` (lexers, incremental highlighting, editing plug-ins, the language-service interface and its UI) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The optional library `widgetbox::code`, built from TextEdit's public hooks alone (design §2 goal 4): a public highlighter interface with hand-written incremental lexers for Lua 5.x, Python 3, C++ and C# (re-lex from the changed line until the lexer state matches; no tree-sitter), auto-indent, bracket and quote pairing and line commands (move, duplicate, comment toggle) as plug-ins, a language-service interface through which the host adds its own completion, diagnostic, hover, signature and definition sources, and the UI those services drive (completion list with snippets, squiggles and gutter markers, hover cards, signature hints, go-to-definition, whole-document formatting), composed by a `CodeEditor` helper. Lexers and highlighting run on Android and iOS. The LSP client that plugs into the same interface is **2f-2** (`2026-10-27-layer2f2-lsp-client.md`).

**Architecture:**
- **A separate static library over public headers.** `src/code/` builds `widgetbox_code` (alias `widgetbox::code`), linking only `widgetbox::core`; every source includes `widgetbox/...` public headers only (no `src/core` include path), as the 2e-2 contract test (`tests/core/test_text_code_contract.cpp`, `tests/core/text_code_toy.hpp`) proved possible. Its patterns are the template: synchronous re-lex in `changed`, lazy lexing of far jumps under a per-update budget, completion accepts with `EditMerge::Typing` at every caret, popups forgotten on their `destroyed`.
- **Data, not widgets, at the edges.** Lexers are stateless `const` objects (`lexLine(line, inState) -> outState`); services are asynchronous (`Reply<T>` callbacks that go stale); `CodeEditor` is a host-owned helper (not a widget) attached to any `TextEdit`, so the kit forces no editor structure.
- **Nothing runs in layout or paint.** All module code runs from TextEdit plug-in hooks, document and TextEdit signals, and Context timers.

**Tech Stack:** C++26 mode (common subset), CMake 4.4, Ninja, doctest 2.4.12, SDL 3.4.18 (examples and smoke only). Compilers: GCC 16.2, Clang 23, NDK r30.

**Spec:** `docs/superpowers/specs/2026-10-24-layer2-editor-kit-design.md` (§2 goal 4 "Optional module `widgetbox::code`. A separate library that uses only those public hooks: pluggable syntax highlighters, with built-in Lua, Python, C++ and C#; … a language-service interface, so the host can add its own completion and diagnostic sources, such as engine API symbols. The toolkit is complete without it."; §3 "Language intelligence on mobile. TextEdit and the highlighters work there", "A full IDE … out of scope"; §4 "Typing in TextEdit (with the code module's highlighting on) lags on a 10k-line file, or completion stalls the UI thread"; §6 "2f" (the highlighter interface with four lexers, auto-indent and bracket pairing plug-ins, the language-service interface, completion, diagnostics, hover, signature help, go-to-definition, host-supplied sources through the same interface; the LSP client is 2f-2), "Highlighting" ("hand-written incremental lexers per language: re-lex from the changed line until the lexer state matches again. Do not use tree-sitter … The highlighter interface is public"), "'Formatting'" (typing-time auto-indent and pairing; whole-document formatting through the service's format request; "no built-in formatter per language"), "Language variants" (standard dialects; variants are the host's through the interface); §8 (behaviour tests, ASan, TSan, a performance test)). Under `docs/superpowers/specs/2026-10-21-widgetbox-design.md` (§6.4 lifetime, §6.7 theming; Android and iOS must run). Scope inputs: `docs/guides/text-edit.md` sections 8-15 (the hooks and "Building a code module"), the notes' "From Layer 2e-1" and "From Layer 2e-2" items marked for 2f (Disposition below). **Depends on** 2e-1 and 2e-2, merged on `main` (HEAD b15e56f); their Decisions, rulings (C1, P2-P16) and Global Constraints apply unchanged.

## Global Constraints

- Everything in 2d-2's Global Constraints, verbatim: the C++26 subset and the iOS 15 bans (no `std::filesystem`, `std::format`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `expected`), and no C++23 library feature missing from the NDK's or Apple's libc++ (heterogeneous `erase`/`find` on standard containers included: erase by iterator or by a `std::string` key, as 2d-1 Task 11 ruled), MIT and no new dependency, no OS calls in core (only `src/sdl3/` touches SDL), ASCII public headers (`\u` escapes in `.cpp`), `-Werror`, single-threaded UI with safe removal from any handler, doctest with no `;` in test names (ctest splits names on it and configure rejects them), layout units, counted (not timed) performance tests.
- **No enumerator named `None`** (X11 macro; `tests/core/test_hostile_macros.cpp`): this plan uses `Severity::Error`, `TriggerKind::Invoked`, `CompletionKind::Text`.
- **Theme rules:** each task that adds built-in rules adds them in the same task to `src/core/themes_builtin.cpp` (`addRules`), `examples/theme_switcher/themes/widgets.wbtheme` (same order, tokens as `$name`) and `kBuiltinTriples` in `tests/core/test_theme_file_examples.cpp`. Rules below use the 2c/2d plans' shorthand; `highlight` is `alpha(primary, 0x33)`, `selection` is `alpha(primary, 0x66)`, `hoverMix`/`pressMix` are addRules' locals.
- **Layout rule:** new containers use `measureCached`/`arrangeCached`; `measure` and `arrange` (and `measureContent`/`placeContent`) run no user code. Signals are emitted from handlers or `afterLayout()`, never from `measure`/`arrange`/`paint`. Public setters emit nothing (as `TextField::setText`).
- **Fluent helpers:** every public `Signal` has an `onName` helper returning the declaring class; subclasses re-declare inherited setters and helpers they expose, returning their own type (`setTooltip` everywhere; `TextEdit` re-declares `setScrollOffset`).
- **Target:** all of 2e lives in `widgetbox::core` (the 2d-1 packaging ruling; `widgetbox::editor` is retired). Only 2f's code module is a separate target (`widgetbox::code`).
- **Builds:** `build` (GCC, SDL3 off), `build-clang` (Clang, SDL3, examples), `build-text-asan`, `build-asan-sdl3`. Every verification step first runs `cmake --build <dir>` and confirms it exited 0: a failed reconfigure or build leaves stale binaries that still pass. Each task runs its own files with `build/tests/widgetbox_core_tests -sf="*test_a.cpp"` (the `=` form; the space form silently filters nothing) and then the whole suite; ASan runs use `build-text-asan/tests/widgetbox_core_tests -sf="*test_a.cpp"`; real-font tests run `build-clang/tests/widgetbox_text_tests -sf="*test_a.cpp"`; SDL tests are filtered with `-R sdl3`. Sanitizer output is grepped for `runtime error` (UBSan prints and continues): `... 2>&1 | grep -c "runtime error"` must print 0.
- **SDL tests and smoke runs** use `SDL_VIDEODRIVER=offscreen`; nothing in this plan opens a window on the user's desktop.
- **Android:** only through `cmake -DJOB=android -P tools/ci/run.cmake` or `tools/mobile/android_smoke.sh` (port 5580). Never a bare `adb`; never emulator-5554, emulator-5556 or device 3B15AB00E3K00000. Never push.
- **Text in core:** core never includes FreeType or HarfBuzz; TextEdit measures only through `Context::fonts()` (`FontProvider`) and `Context::textCache()`. Tests in `tests/core` use `MonoTestFont` (a code point advances `0.6 * size`, lines are `1.2 * size`: 8.4 and 16.8 at the default 14); behaviour that depends on real shaping (clusters, marks, right-to-left) is tested in `tests/text` with `FontSystem`.
- **Positions:** a `TextPosition` column is a byte offset in the line's UTF-8; every position TextEdit stores or reports is on a code-point boundary, and every caret TextEdit places by input is on a caret stop.
- **Host code is user code** (2e-2, verbatim). Plug-in hooks, `contextMenu().aboutToOpen` handlers and the handlers of every new signal may throw, edit the document, change selections, or remove the plug-in, the TextEdit or its window; every call site is inside a dispatch scope and checks the TextEdit is still alive afterwards (the 2b-1 `Watch` pattern). An exception propagates from the handler after the TextEdit's state is consistent.
- **Carried rulings:** pimpl for every public class with state (`std::unique_ptr<Impl>`); every public mutator that can reach widgets or emit holds a `Context::DispatchGuard` (2e-2 P9); `-Wshadow-uncaptured-local` is on through `wb_set_warnings` (call it on every new target); sanitizer trees grepped for `runtime error`; tests never touch the user's own folders (scratch files only under the build tree's `tests/tmp`).
- **2f: public hooks only.** `src/code/**` and `include/widgetbox/code/**` include only `widgetbox/...` public headers, the standard library and their own files; the target has no `src/core` include path and does not link SDL. A step-local grep proves it in every task that adds sources: `grep -rn '#include' src/code include/widgetbox/code | grep -vE '"widgetbox/|<[a-z_]+>|"(lex_scan|code_detail|[a-z_]+)\.hpp"'` prints nothing, and `grep -rn 'SDL' src/code include/widgetbox/code` prints nothing.
- **2f: the toolkit stays complete without it.** `-DWIDGETBOX_CODE=OFF` configures, builds and passes every core, text and SDL test; nothing in core, text or sdl3 includes a `widgetbox/code/` header.
- **2f: services are asynchronous and never stall the UI.** A `LanguageService` may answer later, never, twice, or from inside the request call; the editor never waits for one, drops stale answers, and bounds the UI work per answer (`kMaxCompletionItems`). Threads are 2f-2's (the LSP client); 2f-1 runs on the UI thread only, so its TSan coverage is the existing tsan job running `widgetbox_code_tests`.
- **2f: mobile.** The module (lexers, highlighting, plug-ins, services, the UI) compiles and runs on Android and iOS; only the LSP client (2f-2) is desktop-only.

## Review Focus

1. **Edits that flip the lexer state of the rest of the file** (typing `/*`, `"""`, `[[`, `--[==[`, `R"x(` or `@"` on line 10 of a 100 000-line file, then deleting the opener; undo of a 10 000-line paste; a multi-caret edit touching 100 lines). The visible lines are right after each keystroke, the synchronous work stops at the view's end, the rest is lexed in idle slices of `kIdleLines`, and lexing stops as soon as a line's entering state matches. Tests: Task 5, "an unterminated opener re-lexes to the view's end now and the rest in idle slices", "closing the opener stops at the first matching line", "undo of a large paste re-lexes within the budgets", "a hundred carets re-lex at most a hundred lines plus the state changes".
2. **Hostile text fed to a lexer** (unterminated strings, comments and long brackets; a 1 MB line; NUL and other control bytes; U+FFFD; a C++ raw-string delimiter of 17+ characters or with forbidden characters; a Lua long bracket of level 10 000; f-strings nested 50 deep; a lone backslash at the end of the file; CRLF never reaches it because the document normalises). Spans stay inside the line, sorted and non-overlapping, the lexer is linear in the line (a 1 MB line of any pattern finishes well inside the ctest timeout), and it never crashes. Tests: Task 3 and Task 4, "hostile input keeps spans in bounds" (one per lexer).
3. **Services that misbehave** (a reply called twice, never, after the editor or the TextEdit is gone, synchronously from inside the request, with 100 000 items, with ranges past the line or the document, a service that throws from a request, a service removed while its request is pending). Nothing crashes, the second and stale replies are no-ops, items are capped, ranges are clamped, an exception propagates once and the editor stays usable. Tests: Task 7, "a reply after the editor is gone is a no-op", "a throwing service propagates and the next request works"; Task 8, "a hundred thousand items are capped and filtering stays bounded", "a synchronous reply opens the list in the same event", "ranges past the line are clamped".
4. **Plug-ins at several carets and with selections** (pairing with three carets, typing an opener over a selection, Enter after `{` at two carets, comment toggle over mixed commented lines, moving lines with carets on adjacent lines, a snippet accepted at two carets, Tab inside a snippet with several carets). Each is one undo step that restores the carets it began with, and the result is the same at every caret. Tests: Task 6, "pairing at three carets is one undo step", "an opener over a selection wraps it", "comment toggle comments mixed lines at the common indent", "moving lines with carets on adjacent lines moves the block once"; Task 9, "a snippet at two carets mirrors its tab stops".
5. **Lifetimes crossing** (the TextEdit destroyed while a `CodeEditor` is alive, the `CodeEditor` destroyed with the completion list, hover card and signature hint open, the window closed with the list open, `setDocument` or `setText` while a request is pending, a lexer swapped mid-idle-lex). Nothing dangles, pending replies go stale, popups are removed once, the highlighter starts over. Tests: Task 7, "destroying the TextEdit first leaves the CodeEditor inert", "destroying the CodeEditor with every popup open removes them"; Task 5, "setLexer mid-idle-lex starts over"; Task 8, "setText with the list open closes it and stales the request".

---

## Decisions

- **Staging.** Design §6 lists 2f as one stage; like 2a-2e it is split. 2f-1 (this plan, 11 tasks) is everything that runs on the UI thread and on phones: the module target, the lexers and highlighter, the editing plug-ins, the language-service interface and all the UI it drives, proven with host (in-process) services. 2f-2 (9 tasks) is JSON, JSON-RPC, the child-process transport and the LSP client as one more `LanguageService`.
- **Packaging.** `option(WIDGETBOX_CODE "Build widgetbox::code" ON)`; `add_subdirectory(src/code)` after core (it needs neither text nor SDL). Public headers under `include/widgetbox/code/` (`lexer.hpp`, `highlighter.hpp`, `editing.hpp`, `language_service.hpp`, `snippet.hpp`, `code_editor.hpp`) and the umbrella `include/widgetbox/code.hpp`; `widgetbox.hpp` does not include them (core stays complete without the module). Namespace `wb::code`. Installed as the package component `code` (`find_package(WidgetBox COMPONENTS code)`, `widgetbox::code`). Tests: `tests/code/*.cpp` → `widgetbox_code_tests` (doctest, links `widgetbox::code`; include dirs `tests/common`, `tests/core` for `test_support.hpp`'s `FakePlatform` and `MonoTestFont`; never `src/core`), discovered with `TEST_PREFIX "code: "` plus a whole-suite backstop `widgetbox_code_all`.
- **Span storage** (notes "From Layer 2e-2", "→ 2f follow-up (2f pushes a lexer layer on every line)"): delivered first, inside core, with no API change except one diagnostic. Each span layer keeps one `GapVector<SpanRef>` per line (`struct SpanRef { std::uint32_t offset; std::uint16_t count, capacity; };`, 8 bytes) into one per-layer pool `std::vector<TextSpan>` with free lists per capacity class (1, 2, 3, 4, 6, 8, 12, 16, then ×1.5 rounded up, to 65 535); a line's spans are reallocated only when they outgrow their class; the pool is compacted (one O(spans) pass) when free slots exceed half of it. At most `kMaxSpansPerLine` 65 535 spans per line (the rest dropped after sorting; documented). `std::size_t TextEdit::spanMemoryBytes() const` (the layers' pools' capacity plus the slot vectors, as `TextDocument::lineIndexBytes()` reports its index). Budgets: 10 000 lines × 5 spans ≤ 90 B/line, × 1 span ≤ 26 B/line (from 104 and 56).
- **Lexers** (design "Highlighting", "Language variants").
  - `using LexState = std::uint64_t;` (0 is the start state; a lexer packs its own kind, depth and level bits; the high 32 bits may hold a `LexContext` id). `class LexContext { public: std::uint32_t intern(std::string_view s); std::string_view text(std::uint32_t id) const; std::size_t size() const; };` (ids from 1; strings at most `kMaxInterned` 64 bytes, longer ones are refused with id 0; one context per Highlighter, so a C++ raw-string delimiter round-trips exactly through a 64-bit state).
  - `struct LanguageConfig { std::string lineComment, blockCommentStart, blockCommentEnd; std::vector<std::pair<char, char>> brackets{{'(', ')'}, {'[', ']'}, {'{', '}'}}; std::string quotes{"\"'"}; };`
  - `class Lexer { public: virtual ~Lexer() = default; virtual std::string_view name() const = 0; virtual std::span<const std::string_view> extensions() const = 0; virtual std::span<const std::string_view> classes() const = 0; virtual LexState lexLine(std::string_view line, LexState in, LexContext& ctx, std::vector<TextSpan>& out) const = 0; virtual const LanguageConfig& config() const = 0; virtual int indentChange(std::string_view line, LexState in, LexContext& ctx) const; virtual bool dedentsLine(std::string_view trimmedLine) const; };` `lexLine` clears `out` and fills it with spans whose `cls` is a 1-based index into `classes()`, sorted, non-overlapping, inside the line; it must be a single forward pass over the bytes (no backtracking and no rescans: linear in the line's length; reviewers check this by reading, and the 1 MB hostile lines would time out a quadratic lexer). `indentChange` (default: +1 when the last non-blank byte outside strings and comments is an opening bracket of `config().brackets`, else 0) and `dedentsLine` (default: the trimmed line starts with a closing bracket) serve auto-indent (Task 6).
  - The common class vocabulary (themed `TextSpan.<class>`): `keyword`, `type`, `builtin`, `constant`, `function`, `number`, `string`, `escape`, `comment`, `preprocessor`, `decorator`. A lexer may use any subset (and a host lexer any names; unthemed classes paint as plain text).
  - Built-ins: `std::shared_ptr<const Lexer> luaLexer(), pythonLexer(), cppLexer(), csharpLexer();` `std::shared_ptr<const Lexer> lexerForName(std::string_view)` (`"lua"`, `"python"`, `"cpp"` (also `"c"`, `"c++"`), `"csharp"` (also `"cs"`, `"c#"`), ASCII case-insensitive); `std::shared_ptr<const Lexer> lexerForPath(std::string_view path)` (by extension: `.lua`; `.py`, `.pyi`; `.c`, `.cc`, `.cpp`, `.cxx`, `.h`, `.hh`, `.hpp`, `.hxx`, `.inl`, `.ipp`; `.cs`). Each lexer's `name()` is its LSP language id: `lua`, `python`, `cpp`, `csharp`.
  - Identifiers: ASCII letters, digits, `_`, and every byte ≥ 0x80 (so UTF-8 identifiers stay whole); a function is an identifier followed (after spaces) by `(` that is not a keyword, or the name after `function`/`def`; a type is a built-in type name or (Python, C#) the name after `class`/`struct`/`interface`/`enum`/`record`.
  - What each lexes (Tasks 3-4 test each item): **Lua 5.4** keywords, `nil`/`true`/`false` constants, the standard globals and libraries as builtins, numbers (hex, hex floats with `p`, exponents), `'`/`"` strings with escapes (`\z`, `\x`, `\u{}`, `\ddd`) as `escape`, long strings and comments of any level (`[==[ … ]==]`, `--[[ … ]]`) across lines (state: kind and level, levels above 65 535 clamp and still match exactly by counting), `--` comments, a `#!` first line as a comment, `::label::` as constant, attributes `<const>`/`<close>` as keyword. **Python 3.12** keywords, soft keywords `match`/`case`/`type` as keywords only as a line's first token followed by a space and then neither `=` nor `.` nor `(` (else identifiers), `None`/`True`/`False`, builtins (functions, exceptions, `self`, `cls`), decorators (`@` and the dotted name), numbers (underscores, `0x`/`0o`/`0b`, floats, `j`), strings with any prefix of `r`/`b`/`u`/`f` in either case, single and triple quotes across lines (state: quote, triple, raw, f, and the f-string brace depth up to 15), backslash line continuation inside single-quoted strings, f-string replacement fields lexed as code (nested quotes allowed, 3.12), `{{`/`}}` and escapes as `escape`, `#` comments. **C++26** keywords (the full list including `co_await`, `concept`, `requires`, `consteval`, `constinit`, `contract_assert`, `pre`, `post` contextual as identifiers), built-in types (`int`, `char`, `char8_t`, `bool`, `void`, `auto`, … `wchar_t`) as `type`, `true`/`false`/`nullptr` constants, preprocessor directives to the line's end (with `<…>` and `"…"` as string, backslash continuation carried in the state), `#if 0` … `#endif` as comment (nesting depth in the state, up to 255), `//` comments (continued by a trailing backslash) and `/* */` across lines, strings and characters with `L`/`u`/`U`/`u8` prefixes and escapes, raw strings `R"delim( … )delim"` across lines (delimiter interned; an invalid delimiter (over 16 characters, or containing space, `(`, `)`, `\`) lexes as an ordinary string to the line's end), numbers with `'` separators, binary/hex/octal, suffixes and user-defined literal suffixes, hex floats. **C# 12** keywords and contextual keywords (`var`, `async`, `await`, `yield`, `record`, `init`, `required`, `get`, `set`, `when`, `where`, `with`, `nameof`, `dynamic`, `file`, `scoped`; `value` stays an identifier), built-in type aliases as `type`, `true`/`false`/`null`, preprocessor lines (`#region`, `#if`, …), `//` (and `///`) and `/* */` comments, regular, verbatim (`@"…"` with `""`, across lines) and interpolated (`$"…{expr}…"`, `$@`/`@$`) strings with replacement fields lexed as code (depth in the state), raw string literals (`"""…"""` of 3-15 quotes, `$$"""` interpolation with matching brace counts, across lines), characters, numbers with `_`, `0x`/`0b`, suffixes (`u`, `l`, `ul`, `m`, `f`, `d`).
- **The highlighter** (`highlighter.hpp`; the toy's pattern, made public and general). `class Highlighter { public: static constexpr std::size_t kIdleLines = 2000, kSyncLines = 200; Highlighter(TextEdit& edit, std::shared_ptr<const Lexer> lexer, int priority = 0); ~Highlighter(); Highlighter& setLexer(std::shared_ptr<const Lexer> lexer); const std::shared_ptr<const Lexer>& lexer() const; SpanLayerId layer() const; bool complete() const; std::optional<LexState> stateAt(std::size_t line) const; LexContext& context(); struct Stats { std::uint64_t linesLexed = 0, bytesLexed = 0, idleSlices = 0; }; const Stats& stats() const; void resetStats(); };`
  - It interns the lexer's classes with `TextEdit::spanClass` and maps lexer indices to them; its layer is `spanLayer("syntax", priority)`. Per line it keeps the entering and leaving state (16 bytes/line, in a vector shifted through `changed` by the line delta).
  - In `changed`: re-lex synchronously from the change's first line until a line's entering state equals the one it was lexed with (the rest stays right) or the view's end (the rest goes to the idle timer). From `visibleLinesChanged`: lex to the view's end at once when that is at most `kSyncLines` past the lexed prefix; farther, leave it to the idle timer. The idle timer is a 0-delay Context timer lexing at most `kIdleLines` lines per update, visible lines first. On the document's reset, `setDocument` (seen through `visibleLinesChanged` after a reset) and `setLexer`: start over (spans cleared, idle timer restarted). `stateAt(line)` is the entering state of a line lexed and consistent, else nullopt. A null lexer clears the layer and lexes nothing.
  - Lifetime: the Highlighter is host-owned; it connects with `ScopedConnection`s, cancels its timer in its destructor and on `TextEdit::destroyed` (after which it is inert); its destructor clears its layer when the TextEdit is alive.
- **Editing plug-ins** (`editing.hpp`; design "auto-indent and bracket and quote pairing as plug-ins"; notes "line move, duplicate and comment commands … (2f plug-ins)"). Each is a `TextEditPlugin` constructed with `std::shared_ptr<const Lexer>` (for its config and indent rules) and an optional `Highlighter*` (to know strings and comments by span class and a line's entering state; without one, pairing applies everywhere and auto-indent passes state 0 and a plug-in-local `LexContext`). Default priorities in `CodeEditor`: completion 100, snippet session 90, signature 80, pairing 50, auto-indent 40, line commands 30.
  - `AutoIndentPlugin`: Enter (no Primary/Alt) at every caret inserts `"\n"` plus the line's leading whitespace, one indent unit more when `indentChange(textBeforeCaret, stateAt(line)) > 0`, one less (not below 0) when it is < 0; Enter between a bracket pair (`{|}`) puts the closer on its own line at the original indent with the caret on an indented middle line; typing a text after which `dedentsLine(trimmed line)` becomes true on a line that is only whitespace before it, when the line's indent is not already one unit less than the previous non-blank line's, removes one unit (electric dedent for `}`, Lua `end`/`else`/`elseif`/`until`, Python `else`/`elif`/`except`/`finally`). The indent unit is the TextEdit's (`indentUsingSpaces`, `indentWidth`). Language rules (Task 6 overrides): Lua `indentChange` counts block openers (`function`, `then`, `do`, `repeat`, `{`, `(`) minus closers (`end`, `until`, `}`, `)`) on the line outside strings and comments, sign of the net; Python +1 after a line ending in `:` or an open bracket, -1 after a line whose first token is `return`, `pass`, `raise`, `break` or `continue`; C++ and C# the default.
  - `PairingPlugin`: typing an opener of `config().brackets` or a quote of `config().quotes` with every selection empty inserts the pair at every caret with the carets between (one undo step with the typing: `applyEdits(..., EditMerge::Typing)`), unless the caret is inside a string or comment span (brackets only; quotes still close a string), or the next character is an identifier character, or (quotes) the previous character is an identifier character or the same quote; with non-empty selections, an opener wraps each selection and keeps it selected; typing a closer that this plug-in auto-inserted right after the caret types over it (a per-caret list of auto-inserted closer positions, cleared when the carets leave their lines or the text between changes otherwise); Backspace with every caret between an auto-inserted pair deletes both.
  - `LineCommandsPlugin`: Alt+Up/Alt+Down move the lines touched by the selections up or down by one (blocks of adjacent touched lines move together; no-op at the document's edge; selections move with their text); Primary+Shift+D duplicates the touched lines below (carets on the copies); Primary+/ toggles line comments on the touched lines (uncomment when every non-blank touched line starts, after its indent, with `lineComment` (and one space if present after it); else comment each non-blank line at the block's smallest indent with `lineComment + " "`); Primary+Shift+/ toggles a block comment around each non-empty selection (or the caret's line) with `blockCommentStart`/`End` (removes them when the selection is exactly wrapped). Each command is one undo step (`EditMerge::Never`), refused in read-only mode, and exposed as public calls: `bool moveLines(TextEdit&, int direction)`, `bool duplicateLines(TextEdit&)`, `bool toggleLineComment(TextEdit&)`, `bool toggleBlockComment(TextEdit&)` (free functions in `editing.hpp`, taking the `LanguageConfig`). Shift+Alt+Up/Down stay TextEdit's add-caret keys (2e-1).
- **The language-service interface** (`language_service.hpp`; design "a language-service interface, so the host can add its own completion and diagnostic sources").
  - Data: `enum class Severity : std::uint8_t { Error = 1, Warning, Information, Hint };` `struct Diagnostic { TextRange range; Severity severity = Severity::Error; std::string message, source, code; };` `enum class CompletionKind : std::uint8_t { Text = 1, Method, Function, Constructor, Field, Variable, Class, Interface, Module, Property, Unit, Value, Enum, Keyword, Snippet, Color, File, Reference, Folder, EnumMember, Constant, Struct, Event, Operator, TypeParameter };` (LSP's numbering) `struct CompletionItem { std::string label, detail, documentation, filterText, sortText, insertText; bool snippet = false; std::optional<TextRange> range; std::vector<TextReplace> additionalEdits; CompletionKind kind = CompletionKind::Text; };` (`insertText` empty means `label`; `range` nullopt means the identifier before the caret) `struct CompletionResult { std::vector<CompletionItem> items; bool incomplete = false; };` `struct HoverInfo { std::string text, language; std::optional<TextRange> range; };` (plain text; `language` names a lexer for a code-only hover) `struct ParameterInfo { std::size_t begin = 0, end = 0; std::string documentation; };` (byte range in the signature's label) `struct SignatureInfo { std::string label, documentation; std::vector<ParameterInfo> parameters; };` `struct SignatureHelpInfo { std::vector<SignatureInfo> signatures; std::size_t activeSignature = 0, activeParameter = 0; };` `struct Location { std::string uri; TextRange range; };` `struct DocumentInfo { std::string uri, languageId; std::shared_ptr<TextDocument> document; int tabSize = 4; bool insertSpaces = true; };` `enum class TriggerKind : std::uint8_t { Invoked, Character, Incomplete };` `struct Request { std::shared_ptr<const DocumentInfo> doc; std::uint64_t revision = 0; TextPosition position; };` `struct CompletionRequest : Request { TriggerKind trigger = TriggerKind::Invoked; std::string triggerCharacter; };`
  - `template <class T> class Reply { public: void operator()(T value) const; bool stale() const; };` copyable; backed by a shared state the editor owns; calling it a second time, after it went stale (a newer request of the same kind, the caret or document moved on as the feature's rule says, the editor or TextEdit gone, the service removed) or with no editor does nothing. UI thread only (2f-2 posts before calling). Implemented in the header over `std::shared_ptr<detail::ReplySlot<T>>` with an `std::function<void(T&&)>` the editor sets and clears.
  - `enum Feature : unsigned { FeatureCompletion = 1, FeatureHover = 2, FeatureSignatureHelp = 4, FeatureDefinition = 8, FeatureDiagnostics = 16, FeatureFormatting = 32 };`
  - `class DiagnosticSink { public: virtual ~DiagnosticSink() = default; virtual void publish(std::vector<Diagnostic> diagnostics) = 0; };` (one per service and document, UI thread only; each call replaces that service's diagnostics for the document)
  - `class LanguageService { public: virtual ~LanguageService() = default; virtual std::string_view name() const = 0; virtual unsigned features() const = 0; virtual bool handles(const DocumentInfo&) const { return true; } virtual void open(const std::shared_ptr<const DocumentInfo>&, DiagnosticSink&) {} virtual void close(const DocumentInfo&) {} virtual std::string completionTriggers(const DocumentInfo&) const { return {}; } virtual std::string signatureTriggers(const DocumentInfo&) const { return "(,"; } virtual void complete(const CompletionRequest&, Reply<CompletionResult>) {} virtual void hover(const Request&, Reply<std::optional<HoverInfo>>) {} virtual void signatureHelp(const Request&, Reply<std::optional<SignatureHelpInfo>>) {} virtual void definition(const Request&, Reply<std::vector<Location>>) {} virtual void format(const Request&, Reply<std::vector<TextReplace>>) {} };` A sink stays valid from `open` until `close` returns.
  - Several services: completion results are merged (items from every service with Completion, duplicates by `label` + `insertText` dropped, the higher-priority service's kept); hover texts of every answering service are joined with a blank line in priority order (diagnostic messages at the position come first); signature help and definition take the highest-priority non-empty answer (a lower one shows only when every higher one answered empty); format uses the highest-priority service with Formatting; diagnostics are the union.
- **CodeEditor** (`code_editor.hpp`; the plan's composition helper, host-owned, not a widget).
  - `struct CodeOptions { std::string uri, languageId; std::shared_ptr<const Lexer> lexer; std::string tag = "code"; bool autoIndent = true, pairing = true, lineCommands = true, lineNumbers = true, indentFolding = true, diagnosticsGutter = true; };` (`languageId` empty: the lexer's `name()`; `tag` is set on the TextEdit only when its tag is empty, so a host theme rule `TextEdit.code { font-family: … }` picks a monospace font: see "Monospace" below)
  - `class CodeEditor { public: static constexpr std::size_t kMaxCompletionItems = 2000; static constexpr double kFoldRefreshSeconds = 0.3, kHoverCloseSeconds = 0.3; explicit CodeEditor(TextEdit& edit, CodeOptions options = {}); ~CodeEditor(); TextEdit* textEdit() const; Highlighter* highlighter() const; CodeEditor& setLexer(std::shared_ptr<const Lexer>); CodeEditor& addService(std::shared_ptr<LanguageService> s, int priority = 0); bool removeService(const LanguageService& s); const std::shared_ptr<const DocumentInfo>& documentInfo() const; CodeEditor& setUri(std::string uri); bool triggerCompletion(); bool triggerSignatureHelp(); bool goToDefinition(); bool goToDefinition(TextPosition at); bool formatDocument(); bool nextDiagnostic(bool forward = true); std::vector<Diagnostic> diagnostics() const; std::vector<Diagnostic> diagnosticsAt(TextPosition p) const; bool completionOpen() const; std::vector<std::string> completionLabels() const; bool hoverOpen() const; bool signatureOpen() const; Signal<const Location&> definitionRequested; Signal<> diagnosticsChanged; CodeEditor& onDefinitionRequested(std::function<void(const Location&)> fn); CodeEditor& onDiagnosticsChanged(std::function<void()> fn); };`
  - It owns a `Highlighter` (when a lexer is set), the plug-ins its options enable, a completion/snippet/signature/definition plug-in of its own, a `diagnostics` decoration layer (priority 10) and gutter (`addGutter("diagnostics", lineHeight)` when `diagnosticsGutter`), and its three popups (created lazily in the TextEdit's window overlay, each forgotten on its `destroyed`). `setDocument`/`setText` on the TextEdit: services get `close` then `open` again with a new `DocumentInfo` (same uri), pending replies go stale, popups close. On `TextEdit::destroyed` it closes every service's document, forgets everything and is inert (every call returns false or empty); its destructor removes its plug-ins, layers' contents, gutter and popups when the TextEdit is alive, and closes the documents.
  - Keys (from its plug-in, while focused): Primary+Space completion, Primary+Shift+Space signature help, F12 definition (also Primary+click on an identifier and a "Go to Definition" item through `contextMenuOpening` when a service has Definition), Shift+Alt+F format, F8/Shift+F8 next/previous diagnostic, Escape through the popups' dismissal.
  - Indentation folding when `indentFolding`: `setFoldRegions(indentFoldRegions(doc, tabWidth()))` `kFoldRefreshSeconds` after the last edit (a Context timer) and once at attach.
- **Completion UI.** A dismissible `Popup` tagged `code-completion` (pass-through to the TextEdit) holding a non-focusable `ListView` (`focusable()` and `focusOnPress()` false) over a `StringListModel` of labels, `kCompletionRows` 10 rows tall at most, at least 240 wide, plus a one-line `Label` (tag `code-completion-detail`) showing the current item's `detail` (hidden when empty). Opened at the replaced range's start with `openPopupAt`.
  - Triggers: typing an identifier character when no list is open asks every Completion service with `TriggerKind::Invoked`; typing a character in a service's `completionTriggers` asks that service with `TriggerKind::Character` and the character; Primary+Space asks with `Invoked` (and opens on an empty prefix). While open, typing that keeps the caret inside the same word filters locally; a new request is made only when the word start changes, a trigger character is typed, or the last result was `incomplete` (`TriggerKind::Incomplete`). Moving the caret off the word, a non-empty primary selection, blur, Escape, `setText`/`setDocument` close it.
  - Requests and staleness: one request per service in flight; a new request makes the old replies stale. An answer arriving after more typing in the same word is used, filtered by the current prefix (the request's word start must still be the session's). `kMaxCompletionItems` items are kept per answer (the first ones, after merging); the rest are dropped (counted in `stats`).
  - Filtering and order: an item matches when its `filterText` (or `label`) contains the typed prefix as a case-insensitive subsequence; score: an exact-case prefix 3, a case-insensitive prefix 2, every typed character at a word start (after `_`, a case change or the start) 1, otherwise 0 (a subsequence); sort by score descending, then `sortText` (or `label`) ascending, then label. Filtering is O(items × prefix length) per keystroke; `CodeEditor::Stats::completionItemsScored` counts items scored. No match closes the list.
  - Keys while open (the plug-in's `keyDown`, priority 100): Up/Down/PageUp/PageDown move the highlight (PageUp/Down by `kCompletionRows - 1`), Enter and Tab accept, Escape closes (the popup's dismissal); a row press highlights, a double click accepts. Accept: at every caret, replace the item's `range` (or, at other carets and when nullopt, the identifier before each caret) with the item's text (a snippet's expansion: Task 9), plus `additionalEdits` when they overlap no replaced range (else dropped), in one `applyEdits(..., EditMerge::Typing)`; the carets go after each insertion (or to the snippet's first tab stop).
- **Snippets** (notes "snippets … (2f plug-ins)"; LSP's snippet syntax subset, for completion items with `snippet = true` from any service). `struct SnippetStop { std::size_t number; std::size_t begin, end; };` (byte offsets in the expanded text; number 0 is the final caret) `struct Snippet { std::string text; std::vector<SnippetStop> stops; };` `Snippet parseSnippet(std::string_view source);` grammar: `$n`, `${n}`, `${n:placeholder}` (placeholders nest up to `kMaxSnippetDepth` 8; deeper text is literal), `${n|a,b,c|}` (the first choice), `$name`, `${name}`, `${name:default}` (variables expand to the default or empty; `TM_SELECTED_TEXT` is the empty string), `\$`, `\}`, `\\` (and `\,`, `\|` inside choices) escapes; anything malformed is literal text; numbers above 999 are literal. Expanded text keeps the inserted line's indentation: each `"\n"` in it is followed by the caret line's leading whitespace. After the accept, a snippet session (a plug-in at priority 90) selects every range of the lowest non-zero stop at every caret (mirrored stops edit together as multi-selections), tracks the stops as `Box` decorations of class `snippet` on a `snippet` layer (so TextEdit maps them through edits), Tab moves to the next stop number, Shift+Tab to the previous; reaching `$0` (or the end when there is none), Escape, or a selection outside every stop ends the session and clears the layer. Rule: `TextDecoration.snippet {border alpha(primary, 0x66), borderWidth 1, radius radiusSm}`.
- **Diagnostics UI.** Services' diagnostics (through each one's sink) are merged and pushed as `Squiggle` decorations on the `diagnostics` layer: class `error`, `warning`, `info` (Information) or `hint`; tooltip `message`, plus ` (source code)` / ` (source)` when present; ranges clamped by the TextEdit's normalisation. The gutter shows, per line, a marker of the line's most severe diagnostic (`GutterMarker` classes `error`, `warning`, `info`; hints get none) with all its messages as the tooltip, joined by `"\n"`. `nextDiagnostic` selects the next (wrapping) diagnostic's range start, reveals it and shows the hover card with its messages. `diagnostics()` returns the merged list as mapped (read back from the layer, so positions follow edits). `diagnosticsChanged` is emitted after each sink publish that changed the merged list (from the sink call, which runs from a handler, a timer or a posted job).
- **Hover, signature help and go-to-definition.**
  - Hover: on `hoverRested(at, rect)`, ask every Hover service (`Request{doc, revision, at}`), and show at once the diagnostics at `at`; the card (a `Popup`, not dismissible, tag `code-hover`, a `Column` of wrapped `Label`s at most `kCardMaxWidth` 480 wide: diagnostic messages first (tag `code-hover-diagnostic`), then each answer's text, code-only hovers (non-empty `language`) in a `Label` tagged `code-hover-code`) opens below the hovered position, or above when it does not fit (Popup's flip). `hoverEnded` closes it `kHoverCloseSeconds` later unless the pointer is over the card; a reply after `hoverEnded` is stale. An empty card does not open.
  - Signature help: typing a character of a service's `signatureTriggers` (`(` and `,` by default) or Primary+Shift+Space asks; the hint (a `Popup` tagged `code-signature`: a `Row` of three `Label`s, the active parameter's tagged `active-parameter`, then the signature's documentation and the parameter's in muted `Label`s) opens above the caret (`Placement::Above`). While open, each edit asks again (one request in flight; replies older than the newest dropped); it closes on `)` typed when the reply comes back empty, on Escape, when the caret leaves the line, on blur or an empty answer. Rule: `Label.active-parameter {foreground primary, fontFamily "Inter SemiBold"}`.
  - Go-to-definition: asks every Definition service at the position; with the reply (stale when the selections or the document changed since the request): an empty list does nothing; the first location in this document's uri selects its range and reveals it; another uri emits `definitionRequested(location)` (the host opens it). A Primary+click on an identifier is consumed (and asks) only while a service has Definition; otherwise it falls through to TextEdit's.
  - Formatting: `formatDocument()` asks the highest-priority Formatting service; the reply's edits, when the document's revision is still the request's, apply as one `applyEdits` (one undo step, `EditMerge::Never`); overlapping edits make the whole reply dropped (counted); a stale reply is dropped.
- **Monospace font** (notes "a monospace font (2f decides whether to embed one)"): none is embedded. TextEdit works with any family; Inter's tabular digits keep line numbers aligned; a code font would add about 300 KB to every app that links the module, phones included, for a choice hosts make differently. `CodeOptions::tag` ("code") lets a theme pick one: `TextEdit.code { font-family: "JetBrains Mono" }` after loading it through a theme file's font reference or `FontSystem::addFont` (the guide shows both). The built-in themes add no `TextEdit.code` rule, so the look is unchanged until a host opts in.
- **Syntax colours.** Built-in rules for the eleven classes, picked by `k.isLight` in `addRules` (dark / light): keyword #569CD6 / #0000FF, type #4EC9B0 / #247A93, builtin #DCDCAA / #795E26, constant #569CD6 / #0000FF, function #DCDCAA / #795E26, number #B5CEA8 / #098155, string #CE9178 / #A31515, escape #D7BA7D / #E40000, comment #6A9955 / #008000, preprocessor #C586C0 / #AF00DB, decorator #DCDCAA / #795E26 (`TextSpan.<class> {foreground …}`). In the theme files they read custom tokens `$syntax-<class>`, which every file under `examples/theme_switcher/themes/` that sets `hover-tint` also sets.
- **Out of scope, recorded:** the LSP client and everything over JSON-RPC (2f-2); semantic tokens, folding ranges, code actions and quick fixes, rename, references, document symbols, inlay hints and code lens (the hooks exist: a higher span layer, `setFoldRegions`; a later stage or the host); a user snippet library (a host service returns snippet items); per-language formatters (design "no built-in formatter"); highlighting inside hover code blocks beyond a single-language Label; Unicode identifier classes beyond "every byte ≥ 0x80 is an identifier byte".

### Disposition (2f items from the notes' "From Layer 2e-1" and "From Layer 2e-2"; shared by 2f-1 and 2f-2)

| Item | Disposition |
|---|---|
| The line being composed by an IME is painted without spans (2e-2: "the code module decides") | Kept as is (closed): the preedit is drawn plain and underlined, as TextField draws it, which reads as the IME's own feedback; changing it is a core paint change no hook needs, and the highlighter colours the line again at the commit (its `changed`). Recorded in the guide. |
| Span storage per line (2e-2 final review M6, "→ 2f follow-up") | Delivered: Task 1 (pooled per-layer storage, `spanMemoryBytes()`, counted budgets). |
| A monospace font (2e-1: "2f decides whether to embed one") | Decided: none embedded; `CodeOptions::tag` and a host theme rule pick one (Decisions "Monospace font"). |
| Apple-native text keys (Option+arrows, Cmd+arrows; for TextField and TextEdit together) | Left open, not a code-module item: it changes core's key handling for TextField and TextEdit together and needs a macOS check; recorded for the core text follow-ups (before Layer 3's desktop polish). |
| Line move, duplicate and comment commands (2e-1: "2f plug-ins or host commands") | Delivered: Task 6 (`LineCommandsPlugin` and the free functions). |
| Snippets (2e-1: "2f plug-ins") | Delivered for completion items (LSP snippet syntax subset, tab-stop sessions): Task 9. A user snippet library stays the host's (a service returning snippet items). |
| Semantic tokens, server folding ranges (2e-2 table rows) | Left open: not in design §2's feature list; the hooks (a higher-priority span layer, `setFoldRegions`) are proven by the contract test. |

---

## File Structure

```
CMakeLists.txt                         option WIDGETBOX_CODE; add_subdirectory(src/code)
src/code/CMakeLists.txt (new)          widgetbox_code, widgetbox::code
include/widgetbox/code.hpp (new)       umbrella
include/widgetbox/code/lexer.hpp       LexState, LexContext, LanguageConfig, Lexer, the four lexers, lexerForName/Path
include/widgetbox/code/highlighter.hpp Highlighter
include/widgetbox/code/editing.hpp     AutoIndentPlugin, PairingPlugin, LineCommandsPlugin, moveLines, duplicateLines,
                                       toggleLineComment, toggleBlockComment
include/widgetbox/code/language_service.hpp  Severity, Diagnostic, CompletionKind, CompletionItem, CompletionResult,
                                       HoverInfo, ParameterInfo, SignatureInfo, SignatureHelpInfo, Location, DocumentInfo,
                                       TriggerKind, Request, CompletionRequest, Reply, Feature, DiagnosticSink, LanguageService
include/widgetbox/code/snippet.hpp     SnippetStop, Snippet, parseSnippet
include/widgetbox/code/code_editor.hpp CodeOptions, CodeEditor
src/code/lex_scan.hpp (new)            shared scanning helpers (identifier bytes, numbers, quoted runs, keyword sets)
src/code/lexer.cpp, lexer_lua.cpp, lexer_python.cpp, lexer_cpp.cpp, lexer_csharp.cpp, highlighter.cpp, editing.cpp,
  snippet.cpp, language_service.cpp, code_editor.cpp, code_completion.cpp, code_cards.cpp, code_diagnostics.cpp,
  code_detail.hpp (new)
src/core/text_edit_spans.cpp, text_edit_detail.hpp; include/widgetbox/text_edit.hpp (spanMemoryBytes)
src/core/themes_builtin.cpp; examples/theme_switcher/themes/*.wbtheme; tests/core/test_theme_file_examples.cpp
cmake/WidgetBoxInstall.cmake, cmake/WidgetBoxConfig.cmake.in, tests/consumer_install/*
tests/CMakeLists.txt                   widgetbox_code_tests from tests/code/*.cpp
tests/code/lex_golden.hpp (new)        renders a lexer's spans as "class:text" for golden assertions
tests/code/test_lexer_api.cpp, test_lexer_lua.cpp, test_lexer_python.cpp, test_lexer_cpp.cpp, test_lexer_csharp.cpp,
  test_highlighter.cpp, test_highlighter_perf.cpp, test_editing.cpp, test_language_service.cpp, test_code_diagnostics.cpp,
  test_code_completion.cpp, test_snippet.cpp, test_code_cards.cpp, test_code_editor_perf.cpp (new)
tests/core/test_text_spans.cpp, test_text_hooks_perf.cpp
examples/editor_shell/main.cpp, examples/CMakeLists.txt (link widgetbox::code), examples/theme_switcher/main.cpp,
  tests/mobile/smoke_app.cpp, tests/mobile/CMakeLists.txt, tests/mobile/run_desktop_smoke.cmake,
  tools/mobile/android_smoke.sh, tools/mobile/ios_smoke.sh
README.md, docs/guides/code.md (new), docs/guides/text-edit.md, docs/guides/theming.md,
  docs/superpowers/notes/2026-10-21-layer1a-followups.md
```

---

### Task 1: Compact span storage

**Files:**
- Modify: `src/core/text_edit_spans.cpp`, `src/core/text_edit_detail.hpp`, `include/widgetbox/text_edit.hpp`
- Test: `tests/core/test_text_spans.cpp`, `tests/core/test_text_hooks_perf.cpp`

**Interfaces:**
- Consumes: 2e-2's span layers (`setLineSpans`, `lineSpans`, `clearSpans`, mapping in `adjusting`), `GapVector`.
- Produces: `std::size_t TextEdit::spanMemoryBytes() const;` (doc comment: "the bytes the span layers hold: pools' capacity plus per-line slots; a diagnostic, like TextDocument::lineIndexBytes"); `static constexpr std::size_t TextEdit::kMaxSpansPerLine = 65535;`. No behaviour change otherwise.

- [ ] **Step 1: Write the failing tests:**
  - "span storage costs at most 90 bytes a line at five spans and 26 at one" (`test_text_hooks_perf.cpp`: 10 000 lines, one layer; five spans each: `te.spanMemoryBytes() <= 90 * 10000`; one span each in a fresh TextEdit: `<= 26 * 10000`).
  - "re-pushing a line's spans of the same count allocates nothing new" (`spanMemoryBytes()` unchanged after `setLineSpans` of 5 different spans on 1 000 lines).
  - "clearing most spans compacts the pool" (after `clearSpans(layer, 0, 9000)`: `spanMemoryBytes() <= 90 * 1000 + 8 * 10000`).
  - "a line with more than kMaxSpansPerLine spans keeps the first ones" (70 000 one-byte spans on a 70 000-byte line: `lineSpans(...).size() == 65535`, the first span `{0, 1}`).
  - Every existing case in `test_text_spans.cpp` and `test_text_hooks_perf.cpp` stays as is (mapping and budgets unchanged).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` fails to compile: no `TextEdit::spanMemoryBytes`.
- [ ] **Step 3: Implement** the pooled storage per Decisions "Span storage" (`SpanRef` slots in the existing per-line GapVector, the per-layer pool with capacity-class free lists, compaction when free slots exceed half the pool, the `kMaxSpansPerLine` cut after sorting).
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_core_tests -sf="*test_text_spans.cpp,*test_text_hooks_perf.cpp,*test_text_code_contract.cpp"`, the whole suite, `cmake --build build-text-asan` (exit 0) and `build-text-asan/tests/widgetbox_core_tests -sf="*test_text_spans.cpp,*test_text_hooks_perf.cpp" 2>&1 | grep -c "runtime error"` prints 0 and the run passes.
- [ ] **Step 5: Commit.** `perf(core): pooled per-layer span storage; TextEdit::spanMemoryBytes`

---

### Task 2: The module target, the lexer interface and the syntax colours

**Files:**
- Create: `src/code/CMakeLists.txt`, `include/widgetbox/code.hpp`, `include/widgetbox/code/lexer.hpp`, `src/code/lexer.cpp`, `src/code/lex_scan.hpp`, `tests/code/lex_golden.hpp`, `tests/code/test_lexer_api.cpp`
- Modify: `CMakeLists.txt`, `tests/CMakeLists.txt`, `cmake/WidgetBoxInstall.cmake`, `cmake/WidgetBoxConfig.cmake.in`, `tests/consumer_install/CMakeLists.txt`, `tests/consumer_install/main.cpp`, `src/core/themes_builtin.cpp`, `examples/theme_switcher/themes/widgets.wbtheme` and every token file there that sets `hover-tint`, `tests/core/test_theme_file_examples.cpp`

**Interfaces:**
- Consumes: `TextSpan`, `TextEdit::spanClass`, `Theme::resolve`.
- Produces (lexer.hpp): `LexState`, `LexContext` (`intern`, `text`, `size`; `kMaxInterned = 64`), `LanguageConfig`, `class Lexer` with `name`, `extensions`, `classes`, `lexLine`, `config`, `indentChange`, `dedentsLine` per Decisions "Lexers"; `lexerForName`, `lexerForPath` (returning null until Tasks 3-4 register the built-ins; both search one internal registry `detail::builtinLexers()` in `src/code/lexer.cpp`). `lex_golden.hpp`: `std::string golden(const wb::code::Lexer& lexer, std::string_view text)` (lexes line by line from state 0 with one `LexContext`; renders each line's spans as `class:text` separated by single spaces, lines joined by `'\n'`; a line with no spans renders empty) and `void checkSpans(const wb::code::Lexer& lexer, std::string_view text)` (REQUIREs every span of every line to satisfy `begin < end <= line.size()`, sorted by `begin`, non-overlapping, `cls` in `[1, classes().size()]`).
- Produces (CMake): `widgetbox_code` (`widgetbox::code`, EXPORT_NAME `code`, `wb_set_warnings`, `cxx_std_26`, PIC, MSVC `/utf-8`), `widgetbox_code_tests` (+ `widgetbox_code_all`), component `code` in the package config.
- Built-in rules (and widgets.wbtheme as `TextSpan.keyword { color: $syntax-keyword }` …, triples `{"TextSpan", "<class>", ""}` for the eleven classes): per Decisions "Syntax colours".

- [ ] **Step 1: Write the failing tests** (`test_lexer_api.cpp`, using a `WordLexer` defined in the test: `classes()` = {"keyword"}, marks `if`, keeps a one-bit state for an unterminated `{`):
  - "LexContext interns strings and round-trips their ids" (`intern("abc") == intern("abc")`, `text(id) == "abc"`, ids from 1, a 65-byte string gives 0).
  - "the golden renderer shows each line's classes" (`golden(WordLexer, "if x\nx if") == "keyword:if\nkeyword:if"`).
  - "default indent rules follow config brackets" (`indentChange("f(x) {", 0, ctx) == 1`, `indentChange("x = 1", …) == 0`, `dedentsLine("}") == true`, `dedentsLine("x") == false`).
  - "lexerForName and lexerForPath return null for unknown names".
  - "built-in themes colour every syntax class" (`tests/code`: for `themes::dark()` and `themes::light()`, `resolve("TextSpan", cls, 0).foreground` differs from `resolve("TextSpan", "", 0).foreground` for each of the eleven classes, and equals the table's colour); the triples test in `test_theme_file_examples.cpp` covers the files.
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build`: configure error or compile error (no `widgetbox/code/lexer.hpp`).
- [ ] **Step 3: Implement** the target (`option(WIDGETBOX_CODE … ON)`; `if(WIDGETBOX_CODE) add_subdirectory(src/code)` after core), the interface, `LexContext`, the default indent rules (scan the line skipping `"…"`/`'…'` runs and anything after `config().lineComment`), the registry, the tests' executable (configured only `if(TARGET widgetbox_code)`), the package component (installed with core; `consumer_install` links `widgetbox::code` in its core-only build and calls `wb::code::lexerForName("lua")`), and the rules in all places (custom `syntax-*` tokens in each token file).
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0; GCC with SDL3 off proves the module needs no SDL), `build/tests/widgetbox_code_tests`, `build/tests/widgetbox_core_tests -sf="*test_theme_file_examples.cpp"`, the whole core suite; `cmake -S . -B build-nocode -G Ninja -DWIDGETBOX_CODE=OFF -DWIDGETBOX_BACKEND_SDL3=OFF && cmake --build build-nocode` (exit 0) and `ctest --test-dir build-nocode` passes; `ctest --test-dir build-clang -R consumer` after `cmake --build build-clang` (exit 0); the include and SDL greps of Global Constraints print nothing.
- [ ] **Step 5: Commit.** `feat(code): the widgetbox::code target, the lexer interface and built-in syntax colours`

---

### Task 3: The Lua and Python lexers

**Files:**
- Create: `src/code/lexer_lua.cpp`, `src/code/lexer_python.cpp`, `tests/code/test_lexer_lua.cpp`, `tests/code/test_lexer_python.cpp`
- Modify: `src/code/lex_scan.hpp`, `src/code/lexer.cpp` (registry), `src/code/CMakeLists.txt`

**Interfaces:**
- Consumes: Task 2.
- Produces: `std::shared_ptr<const Lexer> luaLexer();` (`name()` "lua", extensions `{".lua"}`, config `{"--", "--[[", "]]", brackets default, quotes "\"'"}`), `pythonLexer()` ("python", `{".py", ".pyi"}`, `{"#", "", "", default, "\"'"}`); both registered for `lexerForName`/`lexerForPath`.

- [ ] **Step 1: Write the failing tests** (golden strings through `lex_golden.hpp`; one case per item of Decisions "Lexers", e.g.):
  - "lua keywords, constants, builtins and functions" (`golden(*luaLexer(), "local function f(x) return nil end print(x)") == "keyword:local keyword:function function:f keyword:return constant:nil keyword:end builtin:print"`).
  - "lua numbers in every form" (`0x1F 0x1p4 3.5e-2 10` all `number`).
  - "lua escapes inside strings" (`"a\n\x41\u{48}\z"` → `string:"a escape:\n escape:\x41 escape:\u{48} escape:\z string:"`).
  - "lua long strings and comments span lines at any level" (`"x = [==[\na]]b\n]==] y"` → line 0 `string:[==[` (after the plain `x =`), line 1 all string (the `]]` does not close level 2), line 2 `string:]==]`; `--[[` … `]]` likewise as comment; the state after lines 0 and 1 differs from 0 and after line 2 is 0).
  - "a lua long bracket of level 100000 still matches exactly".
  - "python keywords, soft keywords and builtins" (`"match x:"` → `keyword:match`; `"match = 1"` → no span on `match`; `"def f(self): return None"` → `keyword:def function:f builtin:self keyword:return constant:None`).
  - "python string prefixes and triple quotes across lines" (`rb'x'`, `F"{a!r:>{w}}"` with `escape` and code inside braces, `'''` across three lines with the middle line all `string`).
  - "python f-string fields nest quotes and braces" (`f"{d["k"]}"`, 3.12) and "doubled braces are escapes".
  - "a backslash continues a single-quoted python string".
  - "decorators and class names" (`@app.route("/")` → `decorator:@app.route`; `class Foo(Base):` → `keyword:class type:Foo`).
  - "hostile input keeps spans in bounds" (for each lexer, `checkSpans` over: every opener unterminated, a 1 MB line of each of `[`, `"`, `{`, `--[==`, `"""`, NUL bytes, U+FFFD, 50 nested f-strings, a lone backslash at the end, a Lua long bracket of level 10 000).
  - "UTF-8 identifiers stay whole" (`"été = 1"` has no span inside `été`).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0), `build/tests/widgetbox_code_tests -sf="*test_lexer_lua.cpp,*test_lexer_python.cpp"`: FAIL (null lexers).
- [ ] **Step 3: Implement** both lexers per Decisions (state layouts documented at the top of each file; keyword sets as sorted `std::array<std::string_view>` searched with `std::binary_search`).
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), the same filter, the whole code suite, `cmake --build build-text-asan` (exit 0) and `build-text-asan/tests/widgetbox_code_tests -sf="*test_lexer_lua.cpp,*test_lexer_python.cpp" 2>&1 | grep -c "runtime error"` prints 0 and the run passes; the include grep prints nothing.
- [ ] **Step 5: Commit.** `feat(code): Lua 5.4 and Python 3.12 lexers`

---

### Task 4: The C++ and C# lexers

**Files:**
- Create: `src/code/lexer_cpp.cpp`, `src/code/lexer_csharp.cpp`, `tests/code/test_lexer_cpp.cpp`, `tests/code/test_lexer_csharp.cpp`
- Modify: `src/code/lex_scan.hpp`, `src/code/lexer.cpp`, `src/code/CMakeLists.txt`

**Interfaces:**
- Consumes: Tasks 2-3 (`lex_scan.hpp` helpers).
- Produces: `cppLexer()` ("cpp", the C/C++ extensions of Decisions, `{"//", "/*", "*/", default, "\"'"}`), `csharpLexer()` ("csharp", `{".cs"}`, same comments), registered (names `c`, `c++`, `cs`, `c#` too).

- [ ] **Step 1: Write the failing tests** (golden, one per item of Decisions "Lexers", e.g.):
  - "cpp keywords, types, constants and functions" (`"constexpr auto f(int x) -> bool { return nullptr; }"` → `keyword:constexpr type:auto function:f type:int type:bool keyword:return constant:nullptr`).
  - "cpp preprocessor lines with includes and continuations" (`#include <vector>` → `preprocessor:#include string:<vector>`; `#define X \` then `  1` → both lines `preprocessor`).
  - "#if 0 greys a nested block as a comment" (`#if 0` / `#if X` / `int a;` / `#endif` / `#endif` / `int b;` → lines 0-4 comment, line 5 normal).
  - "cpp raw strings across lines with interned delimiters" (`R"xy(a)"b` / `)xy" z` → line 0 `string:R"xy(a)"b`; line 1 `string:)xy"`; `R"(` … `)"`; a 17-character delimiter lexes as a plain string to the line's end and leaves state 0).
  - "cpp numbers with separators and suffixes" (`1'000'000ull 0x1.8p3 0b1010 42_km`).
  - "a backslash continues a cpp line comment".
  - "csharp verbatim, interpolated and raw strings" (`@"a""b` / `c"` across lines; `$"x{a + "y"}z"` with code inside; `$$"""{{x}}"""`-style raw interpolation; `"""` across three lines).
  - "csharp contextual keywords and value" (`var x = await y;` → `keyword:var keyword:await`; `value` no span).
  - "csharp preprocessor and doc comments" (`#region X` preprocessor; `/// <summary>` comment).
  - "hostile input keeps spans in bounds" (as in Task 3, for both lexers, with each one's openers; also an unterminated raw string at the end of the file, a 17-character and a 1 000-character raw delimiter, and 300 nested `#if 0`).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0), `build/tests/widgetbox_code_tests -sf="*test_lexer_cpp.cpp,*test_lexer_csharp.cpp"`: FAIL.
- [ ] **Step 3: Implement** both lexers.
- [ ] **Step 4: Run them to verify they pass.** As Task 3 Step 4 with this task's files.
- [ ] **Step 5: Commit.** `feat(code): C++ and C# lexers`

---

### Task 5: The incremental highlighter and its counted budgets

**Files:**
- Create: `include/widgetbox/code/highlighter.hpp`, `src/code/highlighter.cpp`, `tests/code/test_highlighter.cpp`, `tests/code/test_highlighter_perf.cpp`
- Modify: `include/widgetbox/code.hpp`, `src/code/CMakeLists.txt`

**Interfaces:**
- Consumes: Tasks 2-4; `TextEdit::spanClass`, `spanLayer`, `setLineSpans`, `clearSpans`, `visibleLines`, `visibleLinesChanged`, `destroyed`; `TextDocument::changed`, `reset`, `lineText(line, out)`; `Context::addTimer`/`cancelTimer`.
- Produces: `class Highlighter` per Decisions "The highlighter" (`kIdleLines` 2000, `kSyncLines` 200, `setLexer`, `lexer`, `layer`, `complete`, `stateAt`, `context`, `Stats{linesLexed, bytesLexed, idleSlices}`, `stats`, `resetStats`).

- [ ] **Step 1: Write the failing tests** (`test_highlighter.cpp`, a `Fixture` as the contract test's: FakePlatform, a 600 × 400 window, a TextEdit filling a Column, `cppLexer()` unless stated):
  - "the shown lines are highlighted after the first update" (`lineSpans(h.layer(), 0)` equals a full lex's; `stats().linesLexed <= visible + kSyncLines`).
  - "typing a letter re-lexes one line" (10 000 lines, caret on line 5000 revealed, `resetStats`, `typeText("x")`: `linesLexed == 1`).
  - "an unterminated opener re-lexes to the view's end now and the rest in idle slices" (type `/*` on line 10 with lines 0-23 visible: sync re-lex stops at line 24; spans on 10-23 are comment; then each `ctx.update(0)` lexes at most `kIdleLines`; after enough updates `complete()` and every line is right by a full lex).
  - "closing the opener stops at the first matching line" (then type `*/` on line 12: lines 12-24 re-lexed at most plus the idle pass undoing the earlier change; once complete, every line right).
  - "a far jump is lexed lazily within the per-update budget" (`revealPosition({90000, 0})` on 100 000 lines: the first update lexes at most `kIdleLines + kSyncLines`; the shown lines are right within a bounded number of updates).
  - "undo of a large paste re-lexes within the budgets" (paste 10 000 lines at line 5, undo: each update lexes at most `kIdleLines + view`).
  - "a hundred carets re-lex at most a hundred lines plus the state changes".
  - "setText and setDocument start over" and "setLexer mid-idle-lex starts over" (switch to `luaLexer()` while incomplete: the layer holds only Lua spans once complete; a null lexer clears the layer).
  - "stateAt reports entering states of consistent lines" (inside a block comment: non-zero; unlexed: nullopt).
  - "destroying the TextEdit leaves the highlighter inert" (destroy the window, then `ctx.update(0)` and `~Highlighter` do nothing; ASan-clean).
  - "a raw string delimiter round-trips through the context" (`R"abc(` across 3 lines, then edit the middle line: re-lex stops at the closing line).
  - (`test_highlighter_perf.cpp`) "bytes lexed per keystroke are the edited line's" (`bytesLexed == lineLength(5000)` after one letter), "opening a 100 000-line C++ file lexes the view first" (first update `linesLexed <= 24 + kSyncLines`), "idle lexing never exceeds kIdleLines per update" (over 60 updates, max per update ≤ `kIdleLines`), and for each built-in lexer "highlighting a 10 000-line file completes in one pass" (`linesLexed == 10000` at completion).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build`: compile error (no `highlighter.hpp`).
- [ ] **Step 3: Implement** the Highlighter per Decisions (the toy's algorithm with the lexer, the context, class mapping, visible-first idle slices, stats).
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_code_tests -sf="*test_highlighter*.cpp"`, the whole code suite, the ASan run of the same filter (0 `runtime error`, passes), the include grep.
- [ ] **Step 5: Commit.** `feat(code): Highlighter, incremental and lazy, with counted budgets`

---

### Task 6: Auto-indent, pairing and line commands

**Files:**
- Create: `include/widgetbox/code/editing.hpp`, `src/code/editing.cpp`, `tests/code/test_editing.cpp`
- Modify: `src/code/lexer_lua.cpp`, `src/code/lexer_python.cpp` (`indentChange`, `dedentsLine` overrides), `include/widgetbox/code.hpp`, `src/code/CMakeLists.txt`

**Interfaces:**
- Consumes: Tasks 2-5; `TextEditPlugin`, `TextEdit::applyEdits`, `insertText`, `selections`, `setSelections`, `indentUsingSpaces`, `indentWidth`, `readOnly`, `lineSpans`, `spanClassName`.
- Produces: `class AutoIndentPlugin`, `class PairingPlugin`, `class LineCommandsPlugin` (each `explicit X(std::shared_ptr<const Lexer> lexer, Highlighter* highlighter = nullptr)`; the plug-in drops the pointer on `TextEdit::destroyed`, and `CodeEditor` destroys its plug-ins' highlighter only after removing them), `bool moveLines(TextEdit&, int direction)`, `bool duplicateLines(TextEdit&)`, `bool toggleLineComment(TextEdit&, const LanguageConfig&)`, `bool toggleBlockComment(TextEdit&, const LanguageConfig&)`, per Decisions "Editing plug-ins".

- [ ] **Step 1: Write the failing tests** (`test_editing.cpp`, real input through `ctx.queueEvent` as the contract test does):
  - "Enter keeps the indent and indents after an opener" (C++: `"  if (x) {"` + Enter → line 2 `"      "` with 4-space units; tab units with `setIndentUsingSpaces(false)`).
  - "Enter between braces puts the closer on its own line".
  - "typing a closer on a blank line dedents it" (`}` → one unit less; Lua `end`, `else`; Python `else:`, `elif`, `except`).
  - "lua and python indent rules" (Lua `"function f()"` → +1, `"if a then b end"` → 0; Python `"def f():"` → +1, `"  return 1"` → next line -1, `"x = [1,"` → +1).
  - "pairing inserts the closer and types over it" (`(` → `()` caret between; `)` types over; `f(x)y` is one undo step).
  - "pairing at three carets is one undo step".
  - "an opener over a selection wraps it" (`"abc"` selected, `(` → `"(abc)"` with `abc` still selected; with two selections both wrapped).
  - "no pairing inside strings and comments or before an identifier" (with a Highlighter: inside `"…"` the `(` inserts one character; before `x`, `(` inserts one; `'` after a letter inserts one).
  - "Backspace between an auto-inserted pair deletes both".
  - "comment toggle comments mixed lines at the common indent" (lines `"  a"`, `"    b"`, `""`, `"  // c"` → `"  // a"`, `"  //   b"`, `""`, `"  // // c"`; toggling again restores the original four lines exactly).
  - "block comment toggle wraps and unwraps a selection" (C++ `/* */`; Python has no block comment: returns false).
  - "moving lines with carets on adjacent lines moves the block once" (carets on lines 3 and 4, Alt+Up → both lines moved above line 2, carets follow; at line 0 Alt+Up does nothing; one undo step restores carets).
  - "duplicate lines puts the carets on the copies".
  - "read-only refuses every command" and "Shift+Alt+Up still adds a caret" (TextEdit's own key unaffected).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build`: compile error (no `editing.hpp`).
- [ ] **Step 3: Implement** the plug-ins, the free functions and the Lua/Python indent overrides.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_code_tests -sf="*test_editing.cpp,*test_lexer_lua.cpp,*test_lexer_python.cpp"`, the whole code suite, the ASan run (0, passes), the include grep.
- [ ] **Step 5: Commit.** `feat(code): auto-indent, bracket and quote pairing, line move, duplicate and comment plug-ins`

---

### Task 7: The language-service interface, CodeEditor and diagnostics

**Files:**
- Create: `include/widgetbox/code/language_service.hpp`, `include/widgetbox/code/code_editor.hpp`, `src/code/language_service.cpp`, `src/code/code_editor.cpp`, `src/code/code_diagnostics.cpp`, `src/code/code_detail.hpp`, `tests/code/test_language_service.cpp`, `tests/code/test_code_diagnostics.cpp`, `tests/code/code_fixture.hpp` (the shared window fixture and a scriptable `HostService`)
- Modify: `include/widgetbox/code.hpp`, `src/code/CMakeLists.txt`

**Interfaces:**
- Consumes: Tasks 2-6; `TextEdit::decorationLayer`, `setDecorations`, `decorations`, `addGutter`, `setGutterMarker`, `clearGutterMarkers`, `removeGutter`, `setLineNumbers`, `setFoldRegions`, `indentFoldRegions`, `onContextMenuOpening`, `destroyed`, `setTag`, `revealPosition`; `TextDocument::reset`.
- Produces (language_service.hpp): every type of Decisions "The language-service interface", including `Reply<T>` with `operator()` and `stale()`, and `namespace detail { template <class T> struct ReplySlot; }` (header-defined: `std::function<void(T&&)> deliver; bool done = false;`).
- Produces (code_editor.hpp): `CodeOptions`, `CodeEditor` (all members of Decisions "CodeEditor"), `struct CodeEditor::Stats { std::uint64_t requests = 0, staleReplies = 0, completionItemsScored = 0, completionItemsDropped = 0, formatDropped = 0; }; const Stats& stats() const; void resetStats();`. This task implements construction, options, services (`addService`, `removeService`, `open`/`close`, document replacement, reply staleness), diagnostics (the layer, the gutter, `diagnostics`, `diagnosticsAt`, `nextDiagnostic`, `diagnosticsChanged`), indentation folding and lifetime; the popup features return false until Tasks 8-10.
- `code_fixture.hpp` produces: `struct CodeFixture { wb::test::FakePlatform platform; wb::Context ctx; wb::Window& win; wb::TextEdit& te; explicit CodeFixture(std::string_view text, wb::Size size = {600, 400}); void key(wb::Key, wb::Modifiers = {}); void type(std::string); void click(wb::Vec2, wb::Modifiers = {}); void move(wb::Vec2); wb::Vec2 at(wb::TextPosition) const; void caret(wb::TextPosition); };` and `class HostService : public wb::code::LanguageService` (public members: `std::string serviceName = "host"; unsigned featureSet; std::string triggers;` (its `completionTriggers`); per feature a vector of the requests and one of their replies: `completions`/`completionReplies`, `hovers`/`hoverReplies`, `signatures`/`signatureReplies`, `definitions`/`definitionReplies`, `formats`/`formatReplies`; `bool synchronous = false` with `CompletionResult syncCompletion; std::optional<HoverInfo> syncHover; std::optional<SignatureHelpInfo> syncSignature; std::vector<Location> syncDefinition; std::vector<TextReplace> syncFormat;` answered from inside the request when set; `void publish(std::vector<Diagnostic>)` through the sink stored at `open`; `int opens = 0, closes = 0; bool throwOnNext = false;` (the next request throws `std::runtime_error`)).

- [ ] **Step 1: Write the failing tests:**
  - (`test_language_service.cpp`) "a reply delivers once and later calls do nothing", "a reply after the editor is gone is a no-op" (keep a `Reply` copy, destroy the CodeEditor, call it: no crash, ASan-clean), "a newer request makes the older reply stale", "services open and close with the document" (`open` at `addService`, `close` + `open` on `setText`, `close` at `removeService` and destruction; the `DocumentInfo` has `languageId == "cpp"` from the lexer and the TextEdit's indent settings), "a throwing service propagates and the next request works", "removing a service while its request is pending stales its reply", "destroying the TextEdit first leaves the CodeEditor inert" (every command returns false; destruction is clean), "options install the plug-ins, line numbers, tag and folding" (`te.tag() == "code"` when it was empty, kept when the host set one; `lineNumbers()`; fold regions after `kFoldRefreshSeconds`; `plugins()` holds the enabled ones in priority order), "the toolkit is complete without the module" is the configure check of Task 2 (no test here).
  - (`test_code_diagnostics.cpp`) "diagnostics draw squiggles by severity with their tooltips" (a `HostService` publishes an Error at `{{2,4},{2,9}}` with source "host" and code "E1", and a Hint: the `diagnostics` layer holds `Squiggle` decorations of classes `error` and `hint`; the error's tooltip is `"msg (host E1)"`), "the gutter shows each line's most severe diagnostic" (Warning + Error on one line: one `error` marker whose tooltip has both messages), "two services' diagnostics are merged and each replaces only its own", "ranges past the line or the document are clamped", "diagnostics move with edits and diagnostics() reads them back mapped", "nextDiagnostic wraps and reveals" (F8 and Shift+F8 too), "diagnosticsChanged fires once per changing publish".
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build`: compile error.
- [ ] **Step 3: Implement** the interface, `CodeEditor`'s core and diagnostics per Decisions; a `ScopedConnection` to `TextEdit::destroyed` makes it inert; every public mutator holds a `Context::DispatchGuard` when the TextEdit is in a Context.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_code_tests -sf="*test_language_service.cpp,*test_code_diagnostics.cpp"`, the whole code suite, the ASan run (0, passes), the include grep.
- [ ] **Step 5: Commit.** `feat(code): the language-service interface, CodeEditor and diagnostics`

---

### Task 8: Completion

**Files:**
- Create: `src/code/code_completion.cpp`, `tests/code/test_code_completion.cpp`
- Modify: `src/code/code_editor.cpp`, `src/code/code_detail.hpp`, `src/code/CMakeLists.txt`

**Interfaces:**
- Consumes: Task 7; `TextEdit::openPopupAt`, `closePopups`, `applyEdits`, `Popup` (`setDismissible`, `setPassThrough`, `destroyed`, `closed`), `ListView`, `StringListModel`, `ItemSelection`.
- Produces: `CodeEditor::triggerCompletion`, `completionOpen`, `completionLabels` working per Decisions "Completion UI"; `CodeEditor::kMaxCompletionItems` (2000), `kCompletionRows` (10) as `static constexpr`; an internal `detail::scoreCompletion(std::string_view candidate, std::string_view typed) -> int` (−1 for no match) in `code_detail.hpp`, unit-tested through `tests/code` only via its observable order.

- [ ] **Step 1: Write the failing tests** (`test_code_completion.cpp`, `CodeFixture` + `HostService` with Completion):
  - "typing an identifier asks once and filters locally" (type `r`: one request with `TriggerKind::Invoked`; answer `{"return", "result", "repeat", "xr"}`: the list opens at the word start showing `repeat, result, return, xr` (three prefix matches by label, then the subsequence match); type `e`, `s`: no new request, labels `result`).
  - "a trigger character asks with its character" (service `completionTriggers` = ".", type `a.`: request `{Character, "."}`, list opens after the dot on an empty prefix).
  - "Primary+Space opens on an empty prefix".
  - "a late answer is filtered by the current prefix" (type `r`, `e` before answering the first request: one request only; answering it with `{"repeat", "result", "xr"}` shows `repeat, result`).
  - "an answer for an older word start is stale" (type `r`, move the caret to another line, answer: nothing opens, `stats().staleReplies == 1`).
  - "a synchronous reply opens the list in the same event".
  - "an incomplete result asks again on the next keystroke".
  - "keys move the highlight and Enter accepts at every caret as one undo step" (two carets, type `re`, Down, Enter: both words read `result`; the accept joins the typing run (`EditMerge::Typing`, the contract's rule), so one Primary+Z removes the typed `re` and the completion together at both carets).
  - "an item range and additional edits apply together" (item with `range` covering `res` and an additional edit inserting `#include <x>\n` at line 0: both applied in one step; an overlapping additional edit is dropped).
  - "a hundred thousand items are capped and filtering stays bounded" (answer 100 000 items: `completionItemsDropped == 98000`; each later keystroke `completionItemsScored <= 2000`).
  - "ranges past the line are clamped" (an item range ending at column 500 on a 10-byte line replaces to the line's end).
  - "two services' items are merged without duplicates" (same label+insertText from both: shown once, the higher priority's detail).
  - "the list closes on Escape, blur, caret moves and setText, and setText stales the request".
  - "the window closing with the list open is clean" (ASan) and "destroying the CodeEditor with the list open removes the popup".
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0), `build/tests/widgetbox_code_tests -sf="*test_code_completion.cpp"`: FAIL (`completionOpen()` false).
- [ ] **Step 3: Implement** per Decisions "Completion UI" (the toy's `Completion` generalised: async replies, merging, scoring, the detail line, every-caret accept).
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), the filter, the whole code suite, the ASan run (0, passes), the include grep.
- [ ] **Step 5: Commit.** `feat(code): completion lists driven by language services`

---

### Task 9: Snippets

**Files:**
- Create: `include/widgetbox/code/snippet.hpp`, `src/code/snippet.cpp`, `tests/code/test_snippet.cpp`
- Modify: `src/code/code_completion.cpp`, `src/code/code_editor.cpp`, `src/core/themes_builtin.cpp`, `examples/theme_switcher/themes/widgets.wbtheme`, `tests/core/test_theme_file_examples.cpp`, `include/widgetbox/code.hpp`, `src/code/CMakeLists.txt`

**Interfaces:**
- Consumes: Task 8 (accept), `TextEdit::decorationLayer`, `setDecorations`, `decorations` (mapped stops), `setSelections`.
- Produces: `SnippetStop`, `Snippet`, `Snippet parseSnippet(std::string_view source)`, `kMaxSnippetDepth = 8`, per Decisions "Snippets"; the accept path expands `snippet` items and starts a session.
- Built-in rule (and widgets.wbtheme, triple `{"TextDecoration", "snippet", ""}`): `TextDecoration.snippet {border alpha(primary, 0x66), borderWidth 1, radius radiusSm}`.

- [ ] **Step 1: Write the failing tests** (`test_snippet.cpp`):
  - "parseSnippet expands tab stops, placeholders and choices" (`"for (${1:int} ${2:i} = 0; $2 < ${3|n,m|}; ++$2) {\n\t$0\n}"` → text `"for (int i = 0; i < n; ++i) {\n\t\n}"`, stops 1 `[5,8)`, 2 at three ranges, 3 `[21,22)`, 0 at the empty position after the tab).
  - "nested placeholders and variables" (`"${1:a${2:b}c}"` → `"abc"`, stop 2 inside stop 1; `"${TM_SELECTED_TEXT:x}$UNKNOWN"` → `"x"`).
  - "escapes and malformed input stay literal" (`"\\$1 ${"` → `"$1 ${"`, no stops; a depth-9 nesting keeps the 9th level literal; `$1000` literal).
  - "a snippet completion selects its first stop and Tab walks the stops" (accept a snippet item `"f(${1:x}, ${2:y})$0"`: `x` selected; type `a`; Tab selects `y`; Tab puts the caret after `)` and ends the session (the `snippet` layer is empty)).
  - "mirrored stops edit together" (`"${1:v} = $1"`: typing replaces both).
  - "Shift+Tab goes back and Escape ends the session".
  - "a snippet at two carets mirrors its tab stops" (both carets get the expansion; stop 1 is selected at both).
  - "snippet lines keep the caret line's indentation".
  - "leaving the stops ends the session" (a click elsewhere: layer empty, Tab inserts a tab again).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build`: compile error (no `snippet.hpp`).
- [ ] **Step 3: Implement** the parser, the expansion in accept and the session plug-in (priority 90), plus the rule in all three places.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), `build/tests/widgetbox_code_tests -sf="*test_snippet.cpp,*test_code_completion.cpp"`, `build/tests/widgetbox_core_tests -sf="*test_theme_file_examples.cpp"`, both whole suites, the ASan run (0, passes), the include grep.
- [ ] **Step 5: Commit.** `feat(code): snippet completions with tab-stop sessions`

---

### Task 10: Hover cards, signature help, go-to-definition and formatting

**Files:**
- Create: `src/code/code_cards.cpp`, `tests/code/test_code_cards.cpp`
- Modify: `src/code/code_editor.cpp`, `src/code/code_detail.hpp`, `src/core/themes_builtin.cpp`, `examples/theme_switcher/themes/widgets.wbtheme`, `tests/core/test_theme_file_examples.cpp`, `src/code/CMakeLists.txt`

**Interfaces:**
- Consumes: Task 7; `TextEdit::hoverRested`, `hoverEnded`, `openPopupAt` (`Placement::Above`), `caretRect`, `contextMenuOpening`, `applyEdits`, `revealPosition`; `Popup`, `Column`, `Row`, `Label` (wrap); the hover card is an internal `detail::HoverCard : public Popup` overriding the protected virtual `Widget::hoverWithinChanged(bool)` to know when the pointer is over it.
- Produces: `CodeEditor::triggerSignatureHelp`, `goToDefinition()`, `goToDefinition(TextPosition)`, `formatDocument`, `hoverOpen`, `signatureOpen`, `definitionRequested`; `kCardMaxWidth = 480`, `kHoverCloseSeconds = 0.3` as `static constexpr`; per Decisions "Hover, signature help and go-to-definition".
- Built-in rule (and widgets.wbtheme, triple `{"Label", "active-parameter", ""}`): `Label.active-parameter {foreground primary, fontFamily "Inter SemiBold"}`.

- [ ] **Step 1: Write the failing tests** (`test_code_cards.cpp`):
  - "hover asks the services and shows diagnostics first" (an Error diagnostic at the hovered word and a hover answer `"int x"`: after `kHoverSeconds + 0.1`, the card is open below the word with two Labels: the message, then `int x`).
  - "a hover reply after the hover ended is stale" and "an empty hover opens nothing".
  - "the card stays open while the pointer is over it and closes after kHoverCloseSeconds otherwise".
  - "signature help opens above the caret and highlights the active parameter" (type `f(`: request; answer `{"f(int a, int b)", params [2,7) and [9,14), active 0}`: the card's bottom is `caretRect().y - gap`; the middle Label text is `int a` with tag `active-parameter`; type `1,`: a new request; answer active 1: middle `int b`).
  - "signature help closes on Escape, on an empty answer and when the caret leaves the line".
  - "go-to-definition jumps within the document" (F12, Primary+click and the context-menu item "Go to Definition" each select the target range and reveal it; a stale reply after a caret move does nothing).
  - "a definition in another document is reported" (`definitionRequested` with the location; selections unchanged).
  - "Primary+click falls through without a definition service" (the caret moves as TextEdit's own Primary+click does).
  - "formatting applies the edits as one undo step" (Shift+Alt+F; the reply's three edits applied; one Primary+Z restores the text), "a stale or overlapping format reply is dropped" (`formatDropped` counts).
  - "destroying the CodeEditor with every popup open removes them" (completion, hover and signature open; destroy; ASan-clean; the overlay holds none of them).
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build` (exit 0), `build/tests/widgetbox_code_tests -sf="*test_code_cards.cpp"`: FAIL.
- [ ] **Step 3: Implement** per Decisions, plus the rule in all three places.
- [ ] **Step 4: Run them to verify they pass.** `cmake --build build` (exit 0), the filter, both whole suites, the ASan run (0, passes), the include grep.
- [ ] **Step 5: Commit.** `feat(code): hover cards, signature help, go-to-definition and formatting through services`

---

### Task 11: The budget with the module loaded; the editor shell, mobile smoke, docs and CI

**Files:**
- Create: `tests/code/test_code_editor_perf.cpp`, `docs/guides/code.md`
- Modify: `examples/editor_shell/main.cpp`, `examples/CMakeLists.txt` (the shell and the theme switcher link `widgetbox::code` and define `WB_HAVE_CODE=1` when the target exists, else `0`; their code-module parts are inside `#if WB_HAVE_CODE`), `examples/theme_switcher/main.cpp`, `tests/mobile/smoke_app.cpp`, `tests/mobile/CMakeLists.txt`, `tests/mobile/run_desktop_smoke.cmake`, `tools/mobile/android_smoke.sh`, `tools/mobile/ios_smoke.sh`, `README.md`, `docs/guides/text-edit.md`, `docs/guides/theming.md`, `docs/superpowers/notes/2026-10-21-layer1a-followups.md`

**Interfaces:**
- Consumes: everything above; no new library API (a missing one is a gap in an earlier task: fix it there with its test).
- The editor shell gains a **Script** panel: a `TextEdit` with a `CodeEditor` (Lua, `uri` `"file:///shell/main.lua"`) holding a sample script, and a host `EngineApiService` (in `main.cpp`) offering completion of `Engine.` members (`spawn`, `destroy`, `find`, `log` with snippet `spawn(${1:name}, ${2:x}, ${3:y})`), hover with each member's signature, signature help, definition for `Engine.*` into the script's own `local Engine = …` table line, and a diagnostic (Warning, "unknown Engine member") on every `Engine.<name>` not in the list, re-published 0.3 s after edits. The smoke run adds queued real input: click line 3's end, type `Engine.sp`, check the list shows `spawn`, Enter (the snippet's `name` selected), type `"hero"`, Tab, `1`, Tab, `2`, Tab (the line reads `Engine.spawn("hero", 1, 2)`), type `\nEngine.bogus()` (after 0.4 s the gutter has a `warning` marker on that line), Alt+Up (the line moved up), Primary+/ (commented).
- The theme switcher's TextEdit becomes a C++ sample with a `CodeEditor` (no services), so theme files style the syntax classes.
- The mobile smoke app (linking `widgetbox::code` with the same `WB_HAVE_CODE` switch; with it off the app logs `code-ready` at once, so the scripts' wait holds) gets a second read-only TextEdit with a `Highlighter` over `luaLexer()`; once the first frame painted it with a `keyword` span on line 0, the app logs `WB_SMOKE code-ready` (once), which `run_desktop_smoke.cmake`, `android_smoke.sh` and `ios_smoke.sh` wait for after `textedit-ready`.

- [ ] **Step 1: Write the budget tests** (`test_code_editor_perf.cpp`; 10 000-line C++ file, a `CodeEditor` with every option on, a `HostService` with every feature answering synchronously, 2 000 diagnostics published; counted as 2e-2 Task 8):
  - "typing with the code editor installed costs the visible rows and the re-lexed lines" (100 keystrokes on line 5000: per keystroke `te.stats().linesLaidOut <= 1` and the provider-call bound of 2e-2's "typing with every hook loaded" case, `highlighter()->stats().linesLexed <= 1`, `completionItemsScored` at most the answer's item count).
  - "typing with the completion list open costs the same" and "a service that never replies leaves typing unchanged in cost" (the anti-goal "completion stalls the UI thread": requests are made, nothing waits, per-keystroke counters equal the no-service run's).
  - "publishing 2 000 diagnostics touches each once" (`te.stats().decorationsMapped` unaffected by a publish; markers set ≤ distinct lines).
- [ ] **Step 2: Run them.** `cmake --build build` (exit 0), `build/tests/widgetbox_code_tests -sf="*test_code_editor_perf.cpp"`. A failing budget names unbounded work in an earlier task: fix it there without changing API and record it in the Revision log.
- [ ] **Step 3: Extend the examples and smoke runs** as above. `cmake --build build-clang` (exit 0); `ctest --test-dir build-clang -R "example_editor_shell|mobile_smoke_desktop"` fails until they pass, then passes.
- [ ] **Step 4: Update the docs and notes.** `docs/guides/code.md` (new): the module and its target; lexers (the class vocabulary, state packing, `LexContext`, writing a host lexer for a variant such as Luau, the one-pass rule); the Highlighter's algorithm and budgets; the plug-ins and their keys and priorities; the language-service interface (data types, `Reply` staleness, merging rules, a host-service walkthrough from the shell); `CodeEditor` (options, keys, lifetime); snippets' grammar; theming (classes, `TextEdit.code` and loading a monospace font, the `code-*` tags); mobile (everything here runs there; LSP is 2f-2 and desktop-only); limits (the IME preedit line is drawn plain; no semantic tokens). `text-edit.md` section 15 links it. `theming.md`: the eleven `TextSpan` classes and their `syntax-*` tokens, `TextDecoration.snippet`, `Label.active-parameter`, the popups' tags. README: the module, the component, release notes (`TextEdit::spanMemoryBytes`). Notes: a "From Layer 2f-1" section (Done list, rulings, out-of-scope list) and the Disposition table's rows updated in place in "From Layer 2e-1"/"From Layer 2e-2" ("→ done in 2f-1 Task N" or the ruling).
- [ ] **Step 5: Verify.** The include and SDL greps print nothing; `grep -rn 'widgetbox/code' src/core src/sdl3 src/text include/widgetbox/*.hpp` prints nothing. Then, each after its `cmake --build` exits 0: `ctest --test-dir build --output-on-failure`, `ctest --test-dir build-clang`, `ctest --test-dir build-text-asan 2>&1 | grep -c "runtime error"` (0) and the run passes, `ctest --test-dir build-asan-sdl3`, `ctest --test-dir build-nocode`, `cmake -DJOB=default -P tools/ci/run.cmake`, `cmake -DJOB=tsan -P tools/ci/run.cmake`, `cmake -DJOB=android -P tools/ci/run.cmake` (the mobile smoke logs `code-ready`; the only device step). The `ios` job runs on the macOS CI runner only (not on this machine).
- [ ] **Step 6: Commit.** `feat(examples): the code module in the editor shell, theme switcher and mobile smoke; docs and dispositions for Layer 2f-1`

---

## Revision log

Preflight rulings and final-review fixes are recorded here as they are applied, in the 2b-2e plans' form ("P1: what changed (where)").

Controller rulings on the planner's open decisions (2026-10-27), binding on 2f-1 and 2f-2; the preflight checks the tasks against them:

- F1: `CodeEditor` is a helper the host owns (not a widget, not a plug-in owned by the TextEdit); it goes inert when its TextEdit is destroyed and creates its popups lazily in the window overlay. Accepted.
- F2: one I/O thread per server polls the non-blocking SDL pipes, waiting 1 ms and backing off to 16 ms when idle. Accepted: ≤ 16 ms extra latency after idle is invisible next to a server's own latency.
- F3: the child-process interface (`wb::ProcessLauncher`/`wb::ChildProcess`, `process.hpp`) lives in core like `FileSystem`, implemented by `widgetbox::sdl3`. Accepted.
- F4 (changed): the code module works out of the box with a monospace font. `widgetbox::code` embeds one permissively licensed monospace face (the way core embeds Inter under third_party/inter), with its licence file next to it under third_party/ and in the install. Prefer DejaVu Sans Mono (Bitstream Vera/DejaVu licence) copied from the system's fonts if present, else JetBrains Mono Regular (SIL OFL 1.1). The built-in themes give `TextEdit.code` that family by default; a host's theme rule still overrides it. Core does not grow.
- F5: the eleven `syntax-*` tokens and `TextSpan.<class>` rules live in core's built-in themes (light and dark), so every theme styles code consistently; the span-storage rework is done in core as 2f-1 Task 1. Accepted.

Preflight rulings P1-P21 (`.superpowers/sdd/2026-10-27-layer2f-code-module/preflight.md`, accepted as written on 2026-10-27; each binds the tasks it names). Plan-breaking ones resolved:

- P1 (F4): JetBrains Mono 2.304 (SIL OFL 1.1) is vendored under third_party/ with its licence (Task 2); widgetbox::code links widgetbox::text when it is built, text gains `FontSystem::hasFamily`, and CodeEditor registers the face automatically (Task 7); core does not change.
- P2: a snippet session maps its own stop ranges through document changes (not Box decorations) (Task 9).
- P3: the parseSnippet test's stop 3 is [20,21).
- P4: a Lua long-bracket level is stored exactly (no clamp).
- P9: span pools use an explicit growth policy and compaction that releases capacity, so the per-line budget is deterministic (Task 1).
- P10: CodeEditor never caches a service's features() or trigger strings (LspClient reports none until its server runs).
- P12: the shell smoke's typed string accounts for quote pairing.
- Others: P5 frame stacks for Python 3.12 f-strings and C# 11 raw/interpolated nesting; P6 Lua short strings don't continue across lines; P7 C++/C# lexer gaps (#if 0/#else, raw prefixes, UDLs, @identifiers); P8 golden whitespace and token precedence; P11 late completion ranges revision-checked; P13 WIDGETBOX_CODE=OFF compiled in CI; P14 consumer-install check against the right build; P15 Task 11 budget assertions that measure; P16 Files lists; P17 Review Focus tests; P18 setters and setDocument timing; P19 Highlighter vs the toy (sync paste, visible-first, sizes); P20 no wall-clock wait in the smoke; P21 electric dedent only on whole keywords.
- Task 1 review (2026-10-27): span-pool compaction runs when more than half the pool is unused AND the unused part is at least one span per 8 lines (bounded extra ≤ ~1.5 B/line; each pass paid for by freed capacity).
- Task 2 review (2026-10-27): light-theme syntax colours type #267F99 → #247A93, number #098658 → #098155, escape #EE0000 → #E40000 (same hues), so every class is at least 4.5:1 on the light background #F6F7F9 (Decisions "Syntax colours"; checked by the code test). States: `kLexStateLossy` (bit 63) marks a state that cannot carry what affects later lines (a string `LexContext::intern` refused); `lexStatesMatch(a, b)` is false whenever either is lossy, and the highlighter compares states with it, not `==` (lexer.hpp; Tasks 3-5).
- Task 3 review (2026-10-27): Python soft keywords match/case are keywords only when their logical line ends in a top-level ':' (the class is settled at the line's end); a Lua attrib '<const>'/'<close>' is a keyword only after a local name in a 'local' declaration.
