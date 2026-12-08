# WidgetBox Layer 2: Editor Kit — Design

Status: approved by the user. Implemented (2a–2f, completed before Layer 3 began on 2026-10-31). This extends the approved overall design (`docs/superpowers/specs/2026-10-21-widgetbox-design.md`, §7 "Layer 2"). That document still binds everything not changed here.

## 1. Intent

The user is building a game engine and its editor on WidgetBox. Layer 2 supplies what that editor needs:
- panels that dock anywhere and tear off into their own windows
- menus and toolbars
- the data views (hierarchy, asset browser, tables)
- an inspector that grows with the engine
- a general text editor, with an optional code module for real script editing

The same pieces must serve any desktop tool built later.

What they said:
- "Literally an assortment, easily docked around the window to what I like, but mostly like a Unity layout."
- They have no complaints about how Unity or Godot docking works. Matching that feel is the target, not reinventing it.
- The inspector must handle "anything I need … a game editor is always growing".
- Scripts are Lua, Python, C++ and C#, with "highlighting and formatting" and code completion plus live error underlines "like VS Code".
- They want the asset browser as building blocks, not a ready-made browser: "the library should be flexible".
- Order doesn't matter to them; they will wait until the library is complete.
- Everything must be resizable and adjustable: "a fully fledged GUI toolkit … as long as everything is possible".

## 2. Goals

1. **Unity-like docking.** Panels with tabs, docked into a layout, split by dragging, re-ordered, and torn off into separate OS windows where the platform allows. This must work in embedded mode too, as Layer 1's multi-window design already does. Layouts can be saved and restored.
2. **Building blocks, not applications.** WidgetBox ships general widgets and services; the user composes the editor from them. Nothing in Layer 2 knows about scenes, assets or a particular engine.
3. **An inspector that grows.** It is adapter-based, as the overall design decided. The host supplies property descriptors (name, type, getter and setter, metadata such as range, category and tooltip). WidgetBox draws a fitting editor for each built-in type. The host can register a custom editor for its own types (curves, gradients, asset references) and replace any built-in one. A small optional helper registers C++ types by hand; WidgetBox owns no reflection system.
4. **A general multi-line text editor, plus an optional code module built only from it.** The user asked for this split ("as an optional module made from general pieces"), to match how Qt, GTK and wxWidgets keep code editing separate from their text widgets.
   - **Core: `TextEdit`, a general multi-line text editor widget.** It has fast storage for large files, multiple cursors and selections, undo and redo, find and replace, and read-only mode, and it works for logs, consoles, notes and descriptions. Its public extension hooks are what any code editor needs:
     - styled ranges: colour, weight and background per span
     - decorations: underlines, squiggles and range highlights
     - gutters: line numbers and margin icons or markers
     - folding regions
     - inline and cursor-anchored pop-ups: completion lists, hover cards, signature hints
     - input hooks: auto-indent and bracket pairing as plug-ins
   - **Optional module `widgetbox::code`.** A separate library that uses only those public hooks:
     - pluggable syntax highlighters, with built-in Lua, Python, C++ and C#
     - a client for the Language Server Protocol (LSP) that draws completion lists, diagnostics (error and warning squiggles), hover info and signature help, and supports go-to-definition. It works with the standard servers (clangd, Pyright, lua-language-server, a C# server).
     - a language-service interface, so the host can add its own completion and diagnostic sources, such as engine API symbols

     The toolkit is complete without it. If `widgetbox::code` can't be built from the public hooks alone, the hooks are incomplete.
5. **Data views that scale.** A tree view, a list/table with sortable, resizable columns, and a thumbnail grid. All are virtualized, so 100k rows stay smooth. The asset browser is the user's composition of a tree plus a grid.
6. **The rest of the editor kit:**
   - menu bar and context menus, with keyboard shortcuts and accelerators
   - toolbar
   - splitter
   - numeric drag fields (Unity-style drag on the label)
   - colour picker
   - an editable ComboBox (deferred from Layer 1)
   - modal dialogs, and file open/save dialogs drawn by WidgetBox
   - notifications (toasts)
   - drag and drop between widgets and windows, such as dragging an asset onto an inspector field or a panel tab onto a dock target
7. **A compact "editor density" preset** alongside the existing themes. This is a set of theme tokens: smaller fonts, tighter rows, denser spacing. Everything stays themeable, resizable and scalable, as in Layer 1.

## 3. Non-goals

- An engine-specific editor: no scene view, no hierarchy bound to an ECS, no asset pipeline.
- A reflection system.
- Hosting language servers. The user installs them; WidgetBox launches and talks to them.
- Language intelligence on mobile. TextEdit and the highlighters work there (editing, highlighting), but language servers need child processes, so they are desktop only.
- A full IDE: debugger UI, a git client and a terminal are out of scope. The building blocks should not prevent them.

## 4. Anti-goals: it fails if…

- It looks or feels dated, or is hard to restyle. This carries over from the overall design, and editor density must still look modern.
- Docking feels worse than Unity's: drop targets unclear, layouts that won't restore, or tearing off breaks focus or input.
- Typing in TextEdit (with the code module's highlighting on) lags on a 10k-line file, or completion stalls the UI thread.
- The kit forces an editor structure on the user instead of composing.
- It breaks Layer 1 guarantees: lifetime safety, no user-written event loop, embedded mode, mobile running, or a consistent look everywhere.

## 5. Constraints

All Layer 1 constraints still hold:
- **Language and build:** C++26, the subset all major compilers support; CMake; static libraries.
- **Licence:** MIT.
- **Headers:** ASCII public headers.
- **iOS 15 availability bans:** no `std::filesystem`, `std::format`, float `from_chars`, and so on. Use platform helpers or SDL instead.
- **Backend-agnostic core:** the core library takes no OS calls. Anything that needs the OS goes behind an interface, with an implementation in the SDL3 backend module. That covers file system listing, child processes and the native clipboard.
- **Dependencies:** no new heavy third-party dependency without strong reason. SDL3 already provides file enumeration and path info (`SDL_EnumerateDirectory`, `SDL_GetPathInfo`) and child processes with pipes (`SDL_CreateProcess`). Syntax highlighting does not need a parser generator for Layer 2.

## 6. Decisions

These are my calls unless the user said otherwise.

- **Staging.** Layer 2 ships in six sub-plans, each usable on its own, like Layer 1. The user doesn't mind the order, so the order follows dependencies:
  - **2a — Foundations and chrome:**
    - core APIs the rest need: reparent and insert-at-index; finer layout invalidation (relayout a subtree, not the window); a shaped-text cache
    - a command and shortcut system
    - menu bar and context menus
    - toolbar
    - splitter
    - modal dialog
    - notifications
    - the editor density preset
  - **2b — Data views:**
    - a virtualization core
    - tree view
    - list/table with sortable, resizable columns
    - thumbnail grid
    - the drag-and-drop framework
  - **2c — Docking:**
    - dock spaces, tab stacks, split and drop targets
    - tear-off into OS windows, and re-docking
    - saving and loading layouts as text
  - **2d — Editing widgets:**
    - property grid and inspector adapters
    - numeric drag fields
    - colour picker
    - editable ComboBox
    - file dialogs, through a file-system adapter
  - **2e — Text editor:** core `TextEdit`
    - text storage that scales (piece table)
    - multi-cursor editing, undo and redo, find and replace
    - the public extension hooks: styled ranges, decorations, gutters, folding, anchored pop-ups, input plug-ins
  - **2f — Code module (`widgetbox::code`, optional):**
    - the highlighter interface, with built-in Lua, Python, C++ and C# lexers
    - auto-indent and bracket pairing plug-ins
    - the language-service interface
    - an LSP client: JSON-RPC over a child process via SDL, on a background thread with results posted to the UI thread
    - completion, diagnostics, hover, signature help, go-to-definition
    - host-supplied sources through the same interface
- **Highlighting.** Use hand-written incremental lexers per language: re-lex from the changed line until the lexer state matches again. Do not use tree-sitter in Layer 2. The highlighter interface is public, so a host can plug in tree-sitter or semantic tokens from the LSP later.
- **"Formatting".** The user said "highlighting and formatting". Two things are delivered:
  - typing-time formatting in the editor itself: auto-indent and bracket and quote pairing;
  - whole-document formatting through the language server's format request, which uses clang-format via clangd, and so on.

  There is no built-in formatter per language.
- **Undo.** TextEdit and TextField keep their own undo stacks. Layer 2 also ships a small general `UndoStack` building block (commands with do, undo and merge) for the host's editor-wide undo. Using it is optional.
- **Commands and shortcuts.** A command registry (id, label, shortcut, enabled/checked state) that menus, toolbars and context menus all bind to. On Apple, Cmd stands in for Ctrl. Shortcuts are scoped to a window or a focused panel.
- **File dialogs** are drawn by WidgetBox, as the overall design decided, so they look the same everywhere. File-system access goes through a `FileSystem` adapter: the SDL3 module gives a desktop implementation, and hosts can supply virtual or asset file systems.
- **Drag and drop** is one framework for in-app drags: tabs, tree items, assets onto fields, and between OS windows of the same app. Dragging files in from the OS uses SDL's drop events. Dragging out to other apps is not in Layer 2.
- **Tear-off on Wayland (my call).** Wayland doesn't let an app move its own windows or see the cursor outside them. On Wayland the user's desktop gets a native, degraded mode:
  - tearing off a tab creates a real OS window, which the compositor places and moves;
  - re-docking happens by dragging a tab or the window's tab strip into another WidgetBox window's drop targets (the cursor is inside that window then), or through a "Dock back" action.
  On X11, Windows and macOS, the torn-off window follows the cursor and drop targets light up across windows, Unity-style. The plan tests both paths, and the Wayland path runs on the user's own machine.
- **Platform capabilities (my call).** Full tear-off needs new, optional `PlatformBackend` capabilities: global cursor position, cross-window pointer capture, borderless always-on-top preview windows, raising a window, and the window under a point. Each is queryable, and `wb::sdl3::Platform` implements them where SDL allows. Any host platform that lacks one gets a documented fallback (floating panels inside the main window), so embedded hosts with their own windowing still work.
- **Inspector contract (my call, from "always growing").** The adapter interface covers, from the start:
  - editing several selected objects at once, with a "mixed value" display;
  - arrays, lists and nested objects, with add, remove and reorder;
  - edit transactions: begin and commit around a drag or typing session, so one gesture becomes one undo entry in the host's undo system.
- **Language variants (my call).** The built-in lexers target standard dialects: Lua 5.x, Python 3, C++ and C#. Variants such as Luau or LuaJIT extensions are the host's to plug in through the highlighter interface and its own choice of language server.
- **C# language server (my call).** The first targets are servers that talk over standard input and output (csharp-ls, OmniSharp). The child-process transport sits behind an interface, so a named-pipe transport (Microsoft's Roslyn server) can be added later without API changes.
- **File dialogs on phones (my call).** WidgetBox-drawn file dialogs are desktop only in Layer 2. The `FileSystem` adapter is designed so a host can hand off to the system picker (Android's Storage Access Framework, the iOS document picker) later.
- **Layout persistence** saves the docking layout and panel state as plain text. Its format is a builder's call, but it must be human-readable and survive unknown panel ids.

## 7. Prior work this must respect

- Layer 1 lifetime rules: DispatchGuard, deferred removal, ScopedConnection members, and timers cancelled with their owner.
- Layer 1 popups and overlay: popups never leave their window; native popup windows were deferred to Layer 2. Decide in 2a whether menus and dropdowns may open as OS popup windows when they would overflow.
- Layer 1 multi-window and embedded mode: tear-off must work when the host owns the loop.
- These items from the follow-up notes are assigned to Layer 2:
  - reparent/insert-at-index
  - performance: subtree relayout, the shaped-run cache, focus collection and signals
  - keyboard scrolling of non-focusable scroll areas
  - Radio arrow keys
  - Grid row weights
  - the editable ComboBox
  - Windows path-confinement refinements
  - the theme-file and text items marked for Layer 2

## 8. Quality bar

The overall design's bar, plus:
- Docking, the data views, TextEdit and the code module are tested for behaviour: drag paths, virtualization correctness and editing operations.
- They are checked under the memory and thread checkers.
- Each sub-plan has a performance test: 100k-row tree and table scrolling, and typing in a 10k-line file, both within a frame budget on desktop.

## 9. Left to the builder

- Exact widget APIs, signal names and the layout file format, consistent with Layer 1's naming.
- The data model shape for the tree and table (callbacks or model objects), as long as both virtualize and update incrementally.
- The text storage structure, as long as edits stay fast on large files.
- Visual details of the dock drop targets, as long as they read clearly in both themes and in editor density.
- How the LSP client buffers and debounces requests.
