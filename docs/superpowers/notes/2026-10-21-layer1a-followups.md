# Layer 1a: follow-ups for later plans

These items came out of the Layer 1a reviews. Each one is assigned to the plan that should handle it, and each later plan should fold it into its Global Constraints or tasks.

## Do first, at the start of 1b
- **`operator|` ambiguity on Clang and MSVC.** `operator|(std::uint8_t, WidgetState)` makes `int | WidgetState` ambiguous there. Replace it with a `template<std::integral I> constexpr std::uint8_t operator|(I, WidgetState)` overload. → 1b Task 1
- **Header comments still use the old units.** Several say "logical" where they now mean *layout* units: widget.hpp (`bounds`), event.hpp (`pos`: platform units when queued, layout units in `handleEvent`), painter.hpp and font.hpp. context.hpp has the authoritative units block. → 1b Task 1
- **The plan and spec use stale wording.** They still describe the old units contract and use `TextureId::None` (now `TextureId::Invalid`). → 1b Task 1

## 1b: text
- Pixel snapping for glyphs and the nine-slice. → 1b Task 4
- `BoxLayout::measure` should subtract padding from `available` (needed for text wrapping). → 1b Task 5
- Label text overflows its bounds; elide or clip it. → 1b Task 5

## 1c: SDL3 backend and run modes
- A wake hook for `post()` from other threads, plus a timer/next-deadline seam (needed for a blocking standalone loop, caret blink and tooltips).
- External GPU texture registration (`registerExternalTexture`), for render-to-texture and editor viewports.
- Document the alpha model (straight or premultiplied) and sRGB blending for every backend.
- Document `~Context` teardown order: detached OS windows and renderer textures are not freed by `~Context`.
- A `setPlatform` swap after detached windows exist misroutes `destroyWindow`.
- `setWindowRect` and `setWindowTitle` are never called yet.
- `paintWindow` clears using the context theme, not the root's scoped theme. `wb::App` should enable `clearBackground`.
- Pin `llvm.sh` in CI. **CI has never run, and MSVC and Apple Clang have never compiled this code.**
- Clean up `CMAKE_POLICY_VERSION_MINIMUM` in tests/CMakeLists.txt. The README lists `WIDGETBOX_BACKEND_SDL3`, which is not wired up yet.
- No test covers `deviceLost()` on its own. `destroyTexture` doesn't request a redraw. `layoutSize()` isn't cleaned for a denormal userScale.

## 1d: mobile
- Multi-touch hover: another pointer can steal hover from a capturer, and touch id 0 shares `hoverPointer_` with the mouse.

## 1e: widget set and theme files
- **Must fix:** `Button::label_` is a raw pointer, and it dangles if user code removes `children()[0]`. Extra children added to a Button are never arranged.
- **Must fix, together with ScrollArea:**
  - Click and hover inside-tests ignore ancestor clips.
  - Hover is not recomputed after hide, disable or a layout move until the next pointer Move.
- Decide on a relative state-modifier model (an overlay or tint on hover and press) before writing the theme-file grammar.
- Move focus-ring styling into `Style`.
- A Theme mutated after `setTheme` is never re-resolved, which hot reload needs.
- Containers are hit-testable by default, so full-window overlays swallow clicks. Decide this together with popups and tooltips.
- `nineSlice` uses the whole texture uv, so atlas sub-regions aren't supported.
- Culling uses bounds only, so shadows and focus rings that reach into the clip get culled.

## Layer 2: editor kit
- A reparent / insert-at-index API (`attach` is private). Docking tear-off and tab reordering need it.
- Performance:
  - `updateStyleTree` is O(N·depth) on every update.
  - Any invalidation re-lays out the whole window.
  - `collectFocusable` calls `removalPending` per node.
  - Signal compaction and `connect` are O(n).

## Deferred from 1b
- Full Unicode bidi (UAX #9). Neutrals and digits inside an RTL run reverse with it.
- SDF/MSDF glyphs for scalable game UI (Layer 3).
- UAX #14 line breaking. Lines break at spaces and newlines only.
- Color emoji.
- Font weights and styles via the theme (1e). Today only family names select a face.
- A shaped-run cache (Layer 2 performance). Every paint reshapes its text.
- `nineSlice` atlas sub-regions. Still listed under 1e.
- One `updateTexture` call per rasterized glyph. A backend may want them batched (1c).

## Small, whenever convenient
- The Canvas `<=` change: a fill-anchored child in a zero-width Canvas now overflows.
- A throw in an Up handler leaves the capture live until the next Down.
- `buttonBit` maps negative buttons to bit 0.
- `update()` called from a `destroyed` handler drains posts mid-teardown.
- `~Context` loops forever if teardown handlers keep creating windows.
- Weak tests:
  - Column shrink only asserts `>=`.
  - The small-radius stroke test only checks finiteness.
  - There is no test for skin lerp or `setTheme(nullptr)`.
- Color tests live in test_geometry.cpp.
