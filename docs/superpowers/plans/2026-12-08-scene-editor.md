# Scene Editor Example Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A flagship `widgetbox_scene_editor` example: a WYSIWYG editor for game screens whose design surface is live WidgetBox widgets, shown plain, skinned, or both side by side.

**Architecture:** Plain-data scene model → widgets built from it (rebuilt on change). Everything except the SDL host lives in a GPU-free core library (`widgetbox_scene_editor_core`) with a doctest target, as `game_ui` does; the host is `main.cpp` on `wb::App`. One `UndoStack` owns every edit; the Inspector's `PropertyGrid` pushes onto it.

**Tech Stack:** C++26, CMake, WidgetBox core (+ `widgetbox::sdl3` for the host), doctest.

**Spec:** `docs/superpowers/specs/2026-12-08-scene-editor-design.md`

## Global Constraints

- Desktop only. Target `widgetbox_scene_editor`; core `widgetbox_scene_editor_core` (STATIC, links `widgetbox::core` only, no SDL); tests `widgetbox_scene_editor_tests` (doctest, `TEST_PREFIX "scene_editor: "`, desktop, only with `WIDGETBOX_BUILD_TESTS`). Register them in `examples/CMakeLists.txt` after the `if(ANDROID OR ...) return()`, following the `game_ui` test block. `wb_set_warnings` on all three.
- Files under `examples/scene_editor/` (`core/`, `host/`, `assets/`); tests under `tests/examples/scene_editor/`. Namespace `scene_editor`.
- Only public headers (`include/widgetbox/*.hpp`, never `detail/`).
- Public code: comments explain behaviour; no stage labels, plan/task references or maintainer notes.
- Editor chrome uses `wb::themes::editorDark()`; the plain canvas uses `wb::themes::dark()`; the skinned canvas uses the theme parsed from `assets/scene_skin.wbtheme` (`@base dark;`).
- Design resolution 1280×720 layout units; grid 8 units; minimum node size 8×8.
- `.wbscene` format, exactly: first line `wbscene 1`; then one node per line, two spaces of indentation per depth; `<Type> "<name>" key=value ...`; string values quoted with `\"` and `\\` escapes; vectors `x,y`; bools `true`/`false`; only non-default keys written; the first node is the root Panel. Keys: `anchor offset size text value checked enabled visible tag`. Anchor values: `top-left top top-right left center right bottom-left bottom bottom-right stretch`.
- A failed load, paste or skin parse changes nothing and reports to the Console with the line number.
- Commit trailers on every commit:
  `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>` and
  `Claude-Session: https://claude.ai/code/session_01QXvxqez1FtzKfVmTS4kZNE`.
- Build in `build-gcc`; a test run counts only after `cmake --build` returned 0; grep test output for `runtime error`.

## Review Focus

1. A node deleted then restored by undo, then edited in the Inspector, then undo twice: no dangling pointer, values restored (pinned in Task 2).
2. A `.wbscene` with a bad line, an unknown key, a bad indent, or non-text bytes: an error naming the line, scene unchanged (Task 1).
3. Resizing a node past its opposite edge or below 8×8 from any handle and any anchor: size clamps at 8, the opposite edge stays put (Task 3).
4. Skin source broken mid-typing: last good theme stays on the canvas, the Console shows the diagnostic, fixing the text re-applies (Task 5).
5. Undo/redo that removes selected nodes: the selection is pruned, Inspector and Hierarchy never show a removed node (Task 2, Task 4).

---

### Task 1: Scene model and `.wbscene` format

**Files:**
- Create: `examples/scene_editor/core/scene.hpp`, `scene.cpp`, `format.hpp`, `format.cpp`
- Modify: `examples/CMakeLists.txt` (core library + test target)
- Test: `tests/examples/scene_editor/test_scene.cpp`, `test_format.cpp`

**Interfaces:**
- Produces:
  - `enum class NodeType { Panel, Label, Button, Checkbox, Slider, ProgressBar, TextField, Image };` `std::string_view typeName(NodeType)` (the WidgetBox type name, e.g. "Button") and `std::optional<NodeType> parseType(std::string_view)`.
  - `enum class Anchor { TopLeft, Top, TopRight, Left, Center, Right, BottomLeft, Bottom, BottomRight, Stretch };`
  - `using NodeId = std::uint64_t;`
  - `struct Node { NodeId id; NodeType type; std::string name; Anchor anchor = Anchor::TopLeft; wb::Vec2 offset{}; wb::Vec2 size{160, 40}; std::string text; float value = 0.5f; bool checked = false; bool enabled = true; bool visible = true; std::string tag; Node* parent = nullptr; std::vector<std::unique_ptr<Node>> children; };` Nodes are heap-allocated and never move while alive (the Inspector binds their addresses).
  - `class Scene` (movable, not copyable): `Node& root()`, `const Node& root() const`, `Node* find(NodeId)`, `NodeId newId()`, `Node& insert(Node& parent, std::size_t index, std::unique_ptr<Node>)` (sets parent, assigns ids to any 0 ids in the subtree), `std::unique_ptr<Node> take(Node&)` (detaches; root cannot be taken), `std::size_t indexOf(const Node&)`, `std::unique_ptr<Node> clone(const Node&)` (deep, fresh ids). The root is a Panel "Screen", anchor Stretch.
  - `wb::Rect placeNode(const Node&, wb::Rect parent)`: preset anchors have fractions (ax, ay) ∈ {0, 0.5, 1}; the node's own point at (ax, ay) sits at the parent's point at (ax, ay) plus `offset`; Stretch fills the parent inset by `offset.x` left/right and `offset.y` top/bottom (size unused).
  - `wb::Rect nodeRect(const Node&)` in design space (the root is `{0,0,1280,720}`), composing `placeNode` up the parents.
  - `std::string writeScene(const Scene&)`, `std::string writeNodes(std::span<const Node* const>)` (a fragment: `wbscene 1` then the nodes at depth 0), `std::expected<Scene, FormatError> readScene(std::string_view)`, `std::expected<std::vector<std::unique_ptr<Node>>, FormatError> readNodes(std::string_view)`, `struct FormatError { int line; std::string message; };`
  - `Scene sampleScene()`: a game main menu (title Label, a Panel with Play/Options/Quit Buttons, a volume Slider, a fullscreen Checkbox, a ProgressBar, a TextField for the player name, an Image icon) using several anchors.

- [ ] **Step 1: Write failing tests.** `test_scene.cpp`: insert/take/indexOf/clone keep parent links and unique ids; `placeNode` for every anchor in parent `{100,50,1280,720}` with size `{200,40}` and offset `{10,-6}` (e.g. Center → `{100+640-100+10, 50+360-20-6, 200, 40}`; BottomRight → `{100+1280-200+10, 50+720-40-6, 200, 40}`; Stretch → `{110, 44, 1260, 732}`); `nodeRect` of a nested node. `test_format.cpp`: `writeScene(sampleScene())` round-trips through `readScene` to identical text; defaults are omitted (a fresh Button writes `Button "b"` only); escapes `"a\"b\\c"` round-trip; errors name the line for: missing header, `wbscene 2`, unknown type, unknown key, bad vector, odd indent, a child indented two levels deeper than its parent, a second root, an unterminated string, a `\0` byte; `readNodes` of a 2-root fragment gives two nodes.
- [ ] **Step 2: Run them, expect FAIL** (build error first). `cmake --build build-gcc --target widgetbox_scene_editor_tests && build-gcc/examples/widgetbox_scene_editor_tests`
- [ ] **Step 3: Implement** `scene.*`, `format.*`, the CMake targets.
- [ ] **Step 4: Run, expect PASS.**
- [ ] **Step 5: Commit** `feat(examples): scene editor model and .wbscene format`

### Task 2: Document, edits and undo

**Files:**
- Create: `examples/scene_editor/core/document.hpp`, `document.cpp`
- Test: `tests/examples/scene_editor/test_document.cpp`

**Interfaces:**
- Consumes: Task 1.
- Produces: `class Document`:
  - `Scene& scene()`, `wb::UndoStack& undo()`, `const std::vector<NodeId>& selection()`, `void select(std::vector<NodeId>)` (drops unknown ids and the root), `bool modified() const` (undo stack not clean).
  - `wb::Signal<> changed` (after every mutation, undo and redo; the views rebuild), `wb::Signal<> selectionChanged`.
  - `void load(Scene)` (replaces, clears undo, sets clean, clears selection), `void markSaved()`.
  - Undoable edits, each one undo entry with a label: `NodeId add(NodeId parent, std::size_t index, std::unique_ptr<Node>)`; `void remove(std::vector<NodeId>)` (keeps the taken `unique_ptr`s inside the command so undo re-inserts the same objects); `void setGeometry(NodeId, wb::Vec2 offset, wb::Vec2 size)`; `void setGeometries(std::vector<std::tuple<NodeId, wb::Vec2, wb::Vec2>>)` (a multi-node move as one entry); `void reparent(NodeId, NodeId newParent, std::size_t index)` (refuses the node's own subtree); `std::vector<NodeId> duplicate(std::vector<NodeId>)` (next to each original, offset +16,+16, selected); `std::string copy(std::vector<NodeId>) const` (`writeNodes`); `std::expected<std::vector<NodeId>, FormatError> paste(std::string_view, NodeId parent)`; `void edited(std::string label)` (the Inspector's hook: emits `changed`; the grid pushes its own undo entries).
  - After any undo/redo, `selection()` keeps only ids that still exist.

- [ ] **Step 1: Failing tests:** each edit undoes and redoes to the exact written text (`writeScene` before/after); remove → undo restores the same `Node*` address; Review Focus 1 with a `wb::PropertyGrid` bound through `wb::PropertyClass<Node>` (delete, undo, set `text` through the grid's row editor or `PropertyEditorContext::apply`, undo, undo, compare text); Review Focus 5 (select a node, undo its add, selection empty, `selectionChanged` fired); reparent into own child refused; paste of `"hello"` returns an error and pushes nothing; `modified()` false after `load` and `markSaved`, true after an edit, false again after undo to the save point.
- [ ] **Step 2: Run, expect FAIL.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run, expect PASS.**
- [ ] **Step 5: Commit** `feat(examples): scene editor document with undoable edits`

### Task 3: Scene view and design canvas

**Files:**
- Create: `examples/scene_editor/core/scene_view.hpp`, `scene_view.cpp`, `geometry.hpp`, `geometry.cpp`
- Test: `tests/examples/scene_editor/test_geometry.cpp`, `test_scene_view.cpp`

**Interfaces:**
- Consumes: Tasks 1-2.
- Produces:
  - `geometry.hpp`: `enum class Handle { None, Move, N, NE, E, SE, S, SW, W, NW };` `Handle handleAt(wb::Rect r, wb::Vec2 p, float handleSize)` (corners and edge midpoints, squares of `handleSize`; inside → Move); `struct Geometry { wb::Vec2 offset, size; };` `Geometry dragGeometry(const Node&, wb::Rect parent, Geometry start, Handle, wb::Vec2 delta, float grid /*0 = off*/)` — moves or resizes in design space, snapping the moved edges to the grid, clamping size to ≥ 8 with the opposite edge fixed, and converting back into the node's anchor + offset (so a Center-anchored node resized from its E handle keeps its W edge); Stretch nodes change their insets.
  - `std::optional<NodeId> nodeAt(const Scene&, wb::Vec2 designPoint)`: topmost visible non-root node (later siblings and children over parents).
  - `class SceneView : public wb::Widget` (typeName "SceneView"): shows a Document's scene at 1280×720 scaled uniformly to fit its bounds (letterboxed, centred), its widgets built from the nodes (`Panel`→`wb::Panel` with a `wb::Canvas` inside for children, `Label`, `Button`, `Checkbox`, `Slider`, `ProgressBar`, `TextField`, `Image` with a texture name `"icon/star"` through the Context's texture resolver) with `LayoutParams` anchors/offsets reproducing `placeNode`, tag and enabled/visible applied. Rebuilds on `Document::changed`. `void setPlay(bool)`: in edit mode the view claims the pointer (`claimsPointerAt`) so no scene widget reacts; press selects (`nodeAt`, Primary adds/toggles), drag moves the selection or resizes via handles (one `setGeometries`/`setGeometry` entry per drag, applied live, Escape cancels), arrows nudge by 1 (Shift: grid), Delete removes; paints a 8-unit grid (toggle `setGrid(bool)`), the selection outline and handles over the children. In play mode the scene widgets receive input. `wb::Signal<std::string> activity` reports play-mode interactions ("Button 'Play' clicked", "Slider 'Volume' 0.62").
  - `void SceneView::setSceneTheme(std::shared_ptr<const wb::Theme>)` (applied with `Widget::setTheme` to the scene subtree only; overlay stays editor-styled).

- [ ] **Step 1: Failing tests.** `test_geometry.cpp`: `handleAt` for all nine zones; `dragGeometry` Move with grid snaps the moved edge; resizing E/W/N/S/corners for TopLeft, Center, BottomRight and Stretch keeps the opposite edge fixed (compare `placeNode` rects); Review Focus 3 (drag W handle by +1000 → width 8, E edge unchanged). `test_scene_view.cpp` (headless Context, as `tests/examples/game_ui` builds one): built widget bounds equal `nodeRect` mapped by the view scale for every node of `sampleScene()`; edit-mode press on a Button selects it and the button's `clicked` does not fire; play-mode click fires `clicked` and `activity`; a drag moves the node and one undo restores it; Delete removes; `nodeAt` prefers the child.
- [ ] **Step 2: Run, expect FAIL.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run, expect PASS.**
- [ ] **Step 5: Commit** `feat(examples): scene editor canvas with select, move and resize`

### Task 4: The skin

**Files:**
- Create: `examples/scene_editor/core/skin_art.hpp`, `skin_art.cpp`, `examples/scene_editor/assets/scene_skin.wbtheme`
- Test: `tests/examples/scene_editor/test_skin.cpp`

**Interfaces:**
- Produces: `class SkinArt` (owns pixel-art textures generated at startup on a `wb::Context`, as `examples/skin_gallery/main.cpp` does): `explicit SkinArt(wb::Context&)`, `wb::TextureResolver resolver() const` answering `"skin/<name>"` and `"icon/star"`. `std::string skinThemePath()` (the assets file, through a compile definition `WB_SCENE_EDITOR_ASSETS`). The theme styles every NodeType's WidgetBox type (Panel, Label, Button with hover/press/disabled, Checkbox, Slider track/fill/thumb, ProgressBar, TextField) with nine-sliced textures, an effect (glow or shine) on Button hover, transitions, and the tags `primary` and `danger` for Button.

- [ ] **Step 1: Failing test:** `wb::parseTheme` of the file with the resolver gives no diagnostics; for each NodeType's type name the skinned theme resolves a style different from `themes::dark()` (background or skin set); `primary`/`danger` Buttons differ from the untagged one.
- [ ] **Step 2: Run, expect FAIL.**
- [ ] **Step 3: Implement** art and theme.
- [ ] **Step 4: Run, expect PASS.**
- [ ] **Step 5: Commit** `feat(examples): scene editor pixel-art skin`

### Task 5: The editor

**Files:**
- Create: `examples/scene_editor/core/editor.hpp`, `editor.cpp` (split further by panel if past ~800 lines: `panels.cpp`, `inspector.cpp`), `examples/scene_editor/host/main.cpp`, `examples/scene_editor/icon.svg` (optional)
- Modify: `examples/CMakeLists.txt` (the app, smoke tests)
- Test: `tests/examples/scene_editor/test_editor.cpp`

**Interfaces:**
- Consumes: Tasks 1-4.
- Produces: `struct EditorOptions { std::shared_ptr<wb::FileSystem> files; std::string skinPath; };` `class Editor { public: Editor(wb::Window&, EditorOptions); Document& document(); /* actions the tour and tests call: */ void newScene(); bool openFile(std::string path); bool saveFile(std::string path); void setLook(Look); void setPlay(bool); bool setSkinSource(std::string text) /* false keeps the last good theme */; const std::string& consoleText() const; wb::Signal<std::string> titleChanged; };` `enum class Look { Plain, Skinned, Both };` and `int runTour(Editor&, wb::Context&, std::string tmpDir)` (0 on success; logs each failed check).
- Layout: menu bar (File: New, Open..., Save, Save As..., Quit; Edit: Undo, Redo, Cut, Copy, Paste, Duplicate, Delete, Select All; View: Grid, Snap, Play (F5); Look: Plain, Skinned, Both as a radio group), a toolbar with the same commands, a DockSpace with Palette (GridView or ListView of the eight types; drag onto a canvas adds at the drop point, double-click adds centred in the selected Panel or the root), Hierarchy (TreeView mirroring the tree, selection synced both ways, drag to reorder/reparent through `Document::reparent`, rename by F2 or the Inspector), Canvas (one or two `SceneView`s per Look, the plain one with `themes::dark()`, the skinned one with the skin), Inspector (`PropertyGrid` with `PropertyClass<Node>` per NodeType, only the fields the type uses, the anchor as an Enum, `setUndoStack(document.undo())`, multi-selection edits all), Skin (a TextEdit with the theme source; re-parse 0.3 s after the last edit; Primary+S in it saves the file), Console (read-only TextEdit; load/save/paste/skin diagnostics and play-mode activity). Title `"<file or Untitled>[*] — WidgetBox Scene Editor"`. Shortcuts: Primary+N/O/S/Shift+S/Z/Shift+Z/Y/X/C/V/D/A, Delete, F2, F5.
- Host `main.cpp`: `wb::App` (1600×900, `editorDark`), the SkinArt resolver installed, native files (`wb::FileSystem` native), `--tour` runs `runTour` headless and returns its result; smoke mode via the App's `WIDGETBOX_APP_SMOKE_ITERATIONS` like the other examples.

- [ ] **Step 1: Failing tests** (`test_editor.cpp`, headless): the editor builds with every panel present; `runTour` returns 0 (tour: add a Button from the palette, move it, undo, redo, set its text through the Inspector, switch Look to Both and back, Play mode click, break the skin source (`setSkinSource("Button {")` → false, theme unchanged, console names the line) and fix it, save to tmp, new, open → identical `writeScene`); title shows `*` after an edit and not after save; open of a broken file keeps the scene and logs the line (Review Focus 2); Review Focus 4.
- [ ] **Step 2: Run, expect FAIL.**
- [ ] **Step 3: Implement** editor and host; register `example_scene_editor_smoke` (headless App env, as the hello_world loop) and `example_scene_editor_tour` (`--tour`).
- [ ] **Step 4: Run** the scene editor tests and both ctests, expect PASS; run the full `ctest` in `build-gcc`.
- [ ] **Step 5: Commit** `feat(examples): scene editor`

### Task 6: Docs

**Files:**
- Modify: `README.md` (examples list), `examples/CMakeLists.txt` header comment, `examples/scene_editor/host/main.cpp` header comment (a user-facing tour of the features and shortcuts, like the other examples' headers).

- [ ] **Step 1:** Add the example to README's examples list with one line, and to the CMakeLists header comment.
- [ ] **Step 2:** `cmake -DJOB=docs -P tools/ci/run.cmake` passes (the examples are not in the Doxygen input; the README is).
- [ ] **Step 3: Commit** `docs: list the scene editor example`
