# Scene editor example — design

Status: approved (the user asked for the example and handed over the design: "dive in", 2026-12-08).

## Intent

A flagship example for the public release: one program that shows what WidgetBox can do, where
the eleven existing examples each show a part. It is a small WYSIWYG editor for game screens,
built with WidgetBox, whose design surface is itself a live WidgetBox UI. The same screen is shown
unskinned (the built-in theme) and skinned (textures and effects from a `.wbtheme`), one at a time
or side by side.

Audience: people evaluating the library after the public release, and people learning it. It
must look good, work without surprises, and read as a model of how to structure a real
WidgetBox application.

## Goals

- `examples/scene_editor/`, target `widgetbox_scene_editor` (desktop only), with a smoke ctest.
- A GPU-free core library `widgetbox_scene_editor_core` with a doctest target
  `widgetbox_scene_editor_tests`, like `game_ui`'s core.
- The scene is a tree of nodes. Each node is a widget type and its properties. Containers place
  their children by anchors and offsets (`wb::Canvas`), so a node's place is anchor + offset + size.
- Editor chrome at the editor density (`themes::editorDark()`): menu bar, toolbar, DockSpace with
  Palette, Hierarchy, Canvas, Inspector, Skin and Console panels.
- Edit mode: select by click, Primary+click adds to the selection, drag moves, eight handles
  resize, arrows nudge (Shift: by the grid), snapping to an 8-unit grid (toggleable), drag from the
  Palette to add, drag in the Hierarchy to reorder and reparent, cut/copy/paste/duplicate/delete,
  undo/redo of every edit including Inspector edits (one UndoStack).
- Play mode: the scene's widgets receive input (buttons click and report to the Console,
  sliders drag, text fields type, the skin's hover and press animations run).
- Look: Plain, Skinned, Both (two canvases built from one scene, side by side).
- The skin: pixel-art textures generated at startup through a TextureResolver, and a
  `scene_skin.wbtheme` in the example directory using textures, nine-slices and effects. The Skin
  panel is a TextEdit holding that theme's source; edits re-parse 0.3 s after the last keystroke
  and the skinned canvas updates. Diagnostics go to the Console; a source that fails to parse
  keeps the last good theme.
- Files: New, Open..., Save, Save As... through the file dialog, `.wbscene` text files; the
  title shows the file name and a modified marker; a sample main menu scene on start.
- Widget types in the palette: Panel (a container), Label, Button, Checkbox, Slider, ProgressBar,
  TextField, Image (a generated icon).
- Node properties in the Inspector: name, anchor (an enum of nine presets plus Stretch),
  offset (Vec2), size (Vec2), text, value (0..1 for Slider and ProgressBar, bool for Checkbox),
  enabled, visible, theme tag (string). Properties a type does not use are not shown.

## Non-goals

- The code editor and language server, 3D world anchors, touch controls, mobile builds, C++
  export, multiple screens per file, asset import. Other examples cover the library features
  (editor_shell, game_ui, hud_demo).
- A general-purpose UI designer: no layout containers other than anchored Panels.

## Anti-goals

- Bolted-on features that do not belong in a scene editor.
- Anything that does not work fully: no menu item, button or panel that does nothing.
- Maintainer notes, stage labels or plan references in the example's comments (it is public).

## Constraints

- C++26, the project's warnings (`wb_set_warnings`), the project's style (see the existing
  examples).
- Only public headers under `include/widgetbox/` (no `detail`).
- Headless-testable core: no SDL, no GPU in the core library.
- Smoke test runs headless like the others (`SDL_VIDEODRIVER=offscreen`,
  `WIDGETBOX_APP_HEADLESS=1`, `WIDGETBOX_APP_SMOKE_ITERATIONS`), plus a scripted `--tour` mode
  that exercises add, move, undo, look switch, skin edit and save/load round trip and exits non-zero
  on any failure.
- The `.wbscene` format: line-based text, versioned header line `wbscene 1`, one node per line,
  indentation (two spaces) for children: `<Type> "<name>" key=value ...`; strings quoted with `\"`
  and `\\` escapes. A parse error names the line and keeps the editor's current scene.
- README lists the example; the API reference build stays clean (examples are not part of the
  Doxygen input).

## Approaches

1. **Model → widgets, rebuilt on change** (chosen). The scene model is plain data; a builder
   creates the widget tree from it, and rebuilds the affected subtree after each edit. Undo,
   saving and the two canvases all work on the model; the widgets are a view.
2. Edit the widget tree directly and serialise widgets. Rejected: two canvases would need two
   trees kept in step by hand, and undo would have to snapshot widgets.
3. Draw the scene with the Painter instead of widgets. Rejected: the point is that the scene is
   real WidgetBox widgets, skinned by the theme.

## Left to the builder

File split inside the example, the exact skin art, the sample scene's content, colours and
spacing, which keyboard shortcuts beyond the standard ones.
