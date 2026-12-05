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
- A wake hook for `post()` from other threads, plus a timer/next-deadline seam (needed for a blocking standalone loop, caret blink and tooltips). → 1c-1 Tasks 2, 8, 10
- External GPU texture registration (`registerExternalTexture`), for render-to-texture and editor viewports. → 1c-2 Task 4
- Document the alpha model (straight or premultiplied) and sRGB blending for every backend. → 1c-1 Tasks 3, 6
- Document `~Context` teardown order: detached OS windows and renderer textures are not freed by `~Context`. → 1c-1 Task 3
- A `setPlatform` swap after detached windows exist misroutes `destroyWindow`. → 1c-1 Task 3
- `setWindowRect` and `setWindowTitle` are never called yet. → 1c-1 Tasks 3, 8
- `paintWindow` clears using the context theme, not the root's scoped theme. `wb::App` should enable `clearBackground`. → 1c-1 Tasks 3, 10
- Pin `llvm.sh` in CI. **CI has never run, and MSVC and Apple Clang have never compiled this code.** → 1c-2 Tasks 1, 9
- Borrowing mode, Vulkan: `Context::render()` paints after the host has acquired its command buffer, and painting can call `SDL_CreateGPUTexture` (a new atlas page), which may defragment textures that buffer already references. The documented workaround (sdl3.hpp: paint once before acquiring) narrows it but does not close it. Fix: defer `SDL_CreateGPUTexture` to `record()`, before the copy pass, or make the pre-pass `ctx.update` + paint an API that guarantees no texture creation inside `render()`. → 1c-2 Tasks 2, 3
- Clean up `CMAKE_POLICY_VERSION_MINIMUM` in tests/CMakeLists.txt. The README lists `WIDGETBOX_BACKEND_SDL3`, which is not wired up yet. → 1c-1 Task 1
- No test covers `deviceLost()` on its own. `destroyTexture` doesn't request a redraw. `layoutSize()` isn't cleaned for a denormal userScale. → 1c-1 Task 3

## 1d: mobile
- Multi-touch hover: another pointer can steal hover from a capturer, and touch id 0 shares `hoverPointer_` with the mouse. → 1d Task 1 (`PointerKey` ownership)
- iOS lifecycle: the SDL3 Platform event watch only records background/foreground in an atomic, which processEvent applies later (it must not call Context, or it deadlocks under the post lock). iOS requires GPU work to stop before DID_ENTER_BACKGROUND returns, so 1d needs a synchronous path that stays deadlock-safe, e.g. the watch stops the renderer directly without taking Context locks. → 1d Task 4 (lifecycle is watch-only in SDL 3.4.18: on the owner thread `ctx.suspend`, pause and `waitIdle` before the watch returns; elsewhere the renderer is paused and the event is deferred and woken)

## 1e: widget set and theme files
- Text input: SDL3 sends no `SDL_EVENT_TEXT_INPUT` until `SDL_StartTextInput`, and nothing calls `sdl3::Platform::setTextInput` yet. Focus changes (a text widget gaining or losing focus) must drive it through a `PlatformBackend` hook (e.g. `setTextInput(WindowId, bool)`), or text fields never receive text. (hook and SDL implementation → 1d Tasks 2-3; TextField's acceptsTextInput and caret rect stay in 1e) → 1e-1 Task 11 (`acceptsTextInput`), Task 12 (caret rect, `SDL_SetTextInputArea`)
- `LayoutParams::preferred` is all-or-nothing (`optional<Size>`): a fixed width with content-sized height is impossible (`{420, 0}` means zero height). Make it per-axis optional, or document it loudly. Found by the 1c hello-world example. → 1e-1 Task 2 (`PreferredSize`)
- **Must fix:** `Button::label_` is a raw pointer, and it dangles if user code removes `children()[0]`. Extra children added to a Button are never arranged. → 1e-1 Task 5 (no internal child; children laid out before the text)
- **Must fix, together with ScrollArea:** → 1e-1 Task 3 (`visibleBounds`, hover refresh), Task 8 (tests with ScrollArea)
  - Click and hover inside-tests ignore ancestor clips.
  - Hover is not recomputed after hide, disable or a layout move until the next pointer Move.
- Decide on a relative state-modifier model (an overlay or tint on hover and press) before writing the theme-file grammar. → 1e-1 Task 1 (`ColorMix`); → 1e-2 spells it `mix(color, pct)`
- Move focus-ring styling into `Style`. → 1e-1 Task 1 (`FocusRing`)
- A Theme mutated after `setTheme` is never re-resolved, which hot reload needs. → 1e-1 Task 1 (generations; `assign` for hot reload)
- Containers are hit-testable by default, so full-window overlays swallow clicks. Decide this together with popups and tooltips. → 1e-1 Task 3 (pass-through containers), Task 4 (overlay, Popup), Task 9 (Tooltip)
- `nineSlice` uses the whole texture uv, so atlas sub-regions aren't supported. → 1e-1 Task 2
- Culling uses bounds only, so shadows and focus rings that reach into the clip get culled. → 1e-1 Task 2 (`inkBounds`)

## Layer 2: editor kit
- A reparent / insert-at-index API (`attach` is private). Docking tear-off and tab reordering need it. → out of scope for 1e-1: Layer 2
- Performance: → out of scope for 1e-1: Layer 2
  - `updateStyleTree` is O(N·depth) on every update. → 1e-1 final wave (the inherited theme is passed down)
  - Any invalidation re-lays out the whole window. (A ScrollArea scroll no longer does: 1e-1 final wave translates the children. Every other invalidation still does.)
  - `collectFocusable` calls `removalPending` per node.
  - Signal compaction and `connect` are O(n).

## Deferred from 1b
- Full Unicode bidi (UAX #9). Neutrals and digits inside an RTL run reverse with it. → out of scope for 1e-1 (Layers 2-3), unchanged
- SDF/MSDF glyphs for scalable game UI (Layer 3). → out of scope for 1e-1 (Layers 2-3), unchanged
- UAX #14 line breaking. Lines break at spaces and newlines only. → out of scope for 1e-1 (Layers 2-3), unchanged
- Color emoji. → out of scope for 1e-1 (Layers 2-3), unchanged
- Font weights and styles via the theme (1e). Today only family names select a face. → 1e-1 Task 1 (`Style::fontFamily`; weights by family name). Real weight axes: out of scope (Layer 3).
- A shaped-run cache (Layer 2 performance). Every paint reshapes its text. → out of scope for 1e-1 (Layers 2-3), unchanged
- `nineSlice` atlas sub-regions. Still listed under 1e. → 1e-1 Task 2
- One `updateTexture` call per rasterized glyph. A backend may want them batched (1c). → 1c-1 Tasks 5, 6

## Small, whenever convenient
- `~DispatchGuard` runs `flushDeferred()` from a noexcept destructor: if a destroyed handler queues another window's destroy and that platform's `destroyWindow` throws, `std::terminate` runs (pre-existing; the 1c fix wave added the same exposure while the first exception unwinds). Collect and rethrow after the guard instead. → 1c-2 Task 2
- sdl3.hpp: the `onWindowDestroying` paragraph should mention the `SDL_EVENT_WINDOW_DESTROYED` exception documented at `attachWindow`. → 1c-2 Task 5
- test_platform createWindow-failure test: reset the OVERRIDE hint in a scope guard so a failed REQUIRE cannot poison later tests. → 1c-2 Task 1
- The Canvas `<=` change: a fill-anchored child in a zero-width Canvas now overflows. → out of scope (1c-2 leaves layout.cpp untouched)
- A throw in an Up handler leaves the capture live until the next Down. → out of scope (1c-2 leaves input.cpp untouched)
- `buttonBit` maps negative buttons to bit 0. → out of scope (1c-2 leaves input.cpp untouched)
- `update()` called from a `destroyed` handler drains posts mid-teardown. → 1c-2 Task 2
- `~Context` loops forever if teardown handlers keep creating windows. → out of scope (it needs a policy for `createWindow` during teardown, throw or refuse, and 1c-2 changes no teardown path that reaches it)
- Weak tests: → out of scope (1c-2 does not edit these tests)
  - Column shrink only asserts `>=`.
  - The small-radius stroke test only checks finiteness.
  - There is no test for skin lerp or `setTheme(nullptr)`.
- Color tests live in test_geometry.cpp. → out of scope (1c-2 does not edit these tests)

## From the 1b reviews (assigned to later plans)

### 1c (SDL3 backend and run modes)
- `Effect::Textured` covers both RGBA8 and R8 (coverage) textures. Either the backend picks the shader from each texture's format, or a separate `Effect::Coverage` is added. SDL_GPU has no swizzle. → 1c-1 Task 5 (the backend picks by format; no new Effect)
- `updateTexture` is called once per glyph during painting. The backend must stage these uploads and record the copy pass before the render pass. → 1c-1 Tasks 5, 6
- The page-0 re-zero on eviction is a 1 MB upload that can happen while the previous frame is still in flight. Use `cycle=true`. → 1c-1 Tasks 5, 6
- Embedded-mode docs: hosts that only call `paintWindow` must call `ctx.fonts().beginFrame()` once per frame. → 1c-2 Tasks 3, 7
- Packaging: → 1c-2
  - install/export and `find_package` (spec §5), including the PRIVATE freetype/wb_harfbuzz targets. → 1c-2 Task 8
  - With `BUILD_SHARED_LIBS=ON`, Windows DLLs have no exports. → 1c-2 Task 1
  - MinGW `-mbig-obj` is untested. → 1c-2 Tasks 1, 9
- Atlas edge tests: 1×1, w == page−2/page−1, short coverage span, and checking the border on all 4 sides. → 1c-2 Task 6

### 1d (mobile)
- Tests for eviction while suspended, and that every texture is still live after an eviction. → 1d Task 4 (`test_suspend.cpp`)

### 1e (widget set and theme files)
- TextField needs a caret and hit-test API on `FontProvider`: line ranges, and the caret x for every cluster, including spaces and trailing spaces, which layout drops. Never use `measure(prefix)` for this. → 1e-1 Task 10 (`caretStops`)
  - The HarfBuzz path emits glyphs for interior spaces and MonoTestFont doesn't, so don't rely on either behaviour.
  - Real tab stops are also needed. Today a tab is a fixed 4 × space advance. → 1e-1 Task 10
- Any widget-level GlyphRun cache must be invalidated on atlas eviction. Consider adding a generation counter. → 1e-1 Task 10 (`atlasGeneration`; no 1e widget caches runs)
- Make `maxPages` adaptive. Eviction thrashes when one frame's working set exceeds it. → 1e-1 Task 10
- Nine-slice: tests for adjacent cells meeting, shrink, and fractional scales. Borders shift by ±1 px with no uv adjustment. → 1e-1 Task 2
- Painter test gaps: SdfText passthrough, the A,B,A page pattern, and a short pages array. → 1e-1 Task 2
- `WidgetState | int` yields `int` (asymmetric). → 1e-1 Task 1

### Small, whenever convenient
- `-Wno-#warnings` on the test targets has no explanatory comment. → 1c-1 Task 1
- A shrink that only reduces a glyph to fit a page (px ≤ maxRasterPx) keeps 4 subpixel buckets, which only wastes atlas space. → out of scope (the cache key is computed before rasterization, so the fix needs a size probe. It wastes atlas space only.)
- A zero-width control character prevents trailing-space trimming. → out of scope (1c-2 leaves `src/text/layout.cpp` untouched)

## From the 1c-2 final review

### Small, whenever convenient
- Install: the public headers of a component that is not installed (configure printed `WidgetBox: not installing <component>: <reason>`) are still installed under `include/widgetbox/`. They are harmless, because `find_package` refuses the missing component, but the install should skip them.

## From Layer 1d (mobile)

### Later (Layer 4, or a 1d follow-up once a device shows the need)
- Gestures (the 1d pointers to "Layer 4"): done in Layer 4a. Touch long-press menus and selection: done in Layer 4b.
- Android activity re-creation ends the app. A configuration change that `configChanges` cannot cover (an overlay or theme-colour change, a display-size change, a SIM swap) re-creates the activity, and SDL 3.4.18 then ends `main` and calls `System.exit(0)` (documented in `docs/guides/mobile.md`, section 3). Evaluate `SDL_HINT_ANDROID_ALLOW_RECREATE_ACTIVITY` with a re-attach that does not quit (the App keeps running and re-binds the new activity's surface), and adding `density` to `configChanges`. → out of scope for 1e-1: Layer 4

## From the 1e-1 plan (spec items)
- The Layer 1 widget list (spec §7): Label, Button, Checkbox, Radio, Slider, ProgressBar, TextField, Dropdown, ScrollArea, Image, Panel/Frame, Spacer/Separator, Tooltip. → 1e-1 Tasks 5-9 and 11 (a frame is a Panel tagged `frame`)
- An editable ComboBox (spec §7 "Dropdown/ComboBox"). → accepted as Layer 2; the select-only Dropdown (1e-1 Task 9) meets Layer 1
- Gamepad focus navigation (spec §7). → already met by 1a (D-pad and A); 1e-1 Task 4 adds B to close popups, Task 7 the D-pad on Slider. Sticks and focus maps: Layer 3
- An IME/composition-aware text field (spec §6.6). → 1e-1 Task 12
- Theme files with hot reload, the CSS-like grammar and token references (spec §6.7.4). → 1e-2 Tasks 1, 3 and 5 (grammar and parser; `ThemeFile` content polling; `docs/guides/theming.md`)
- Image decoding (stb_image, nanosvg) and a host loader callback (spec §6.7.3). → 1e-2 Tasks 2 and 3 (`decodeImage`, `ImageAsset`, `ThemeFileOptions::loadImage`)
- The theme switcher example update (spec §7 examples). → 1e-2 Task 4

## From the 1e-1 final review

### Layer 2 (accessibility and keyboard)
- A ScrollArea with no focusable descendant cannot be scrolled from the keyboard: PageUp/PageDown/Home/End reach it only by bubbling from a focused descendant, and the ScrollArea itself is not focusable. Decide with the Layer 2 accessibility work (a focusable viewport, or a scroll-target notion). → Layer 2
- Arrow-key selection inside a Radio group (arrows move and check within the group, Tab leaves it, as in native toolkits). Today arrows move focus spatially, as for every widget. → Layer 2

## From the 1e-1 final re-review
- Dropdown's measured-width cache is keyed on the provider pointer. `FontSystem::addFont` after first layout, or a reused provider address, leaves it stale until the theme, scale or style changes. Key on a provider generation as well. → done in the 1e-2 final fix wave: the cache is also keyed on `FontProvider::fontsGeneration()`, which `FontSystem::addFont` bumps
- Release note: ScrollArea scrolling now translates the laid-out children instead of re-arranging them. A custom widget that caches window coordinates or does virtualisation in `arrange()` must use `scrolled` instead. → release notes
- The dark Slider track on `surfaceRaised` (a Slider inside a popup) has low contrast (a 15-step channel delta). → theme polish, Layer 3
- A throwing `TextEditingEvent` handler escapes `Context::setPlatform` after the switch, and the remaining windows are not notified. Collect the exception and rethrow it after the loop. → small, whenever convenient

## From 1e-2 Task 2 (image decoding)
- Carry into `docs/guides/theming.md` (1e-2 Task 5), in this order: (1) SVG, PNG and JPEG decoding is bounded against the known pathological inputs (zlib bombs, SVG dash, flatten, crossing-edge and per-shape pass blow-ups, gradient-stop copies, oversized sources; the limits are listed at `decodeImage` in `image.hpp`). (2) Theme images are expected to be trusted developer assets: ThemeFile decodes them on the UI thread. (3) Decode untrusted images off the UI thread (`decodeImage` is thread-safe), then upload with `ImageAsset` on the UI thread. (4) Residual risk: the SVG cost estimate is calibrated on one desktop at -O2, not proven, so an unknown pathological SVG may still take seconds or a few hundred MB, and a slow device scales every time up; a valid 64 M px PNG or JPEG takes seconds and over 1 GB. → done in 1e-2 Task 5 (theming.md section 7)
- The SVG limits put large SVGs below the PNG area limit (a full-size fill fits up to about 5000 x 5000 px). If a real asset needs more, raise `kMaxCost` in `image_decode.cpp` rather than adding exceptions.
- Remaining vendored issues seen only with `-fsanitize=float-cast-overflow`: nanosvgrast.h:878 casts an out-of-range slope for near-horizontal edges (the value is never used), and nanosvg.h:2311 casts NaN for a NaN arc inside `nsvgParse`. Fixing either means patching the pinned files.

## From 1e-2 Task 3 (ThemeFile)
- `ThemeFileOptions::loadFont` returns void, so a host loader (App's `detail::addThemeFont`) cannot put "fonts need a loader" or "the font file was rejected" into `ThemeFile::diagnostics()`; App only logs them. Consider a return value (an optional Warning message) that ThemeFile adds to the parse's diagnostics. The guide documents that font warnings reach only the log (theming.md section 4). → small, whenever convenient (1e-2 final fix wave: these warnings are now located at the `@font` in the `.wbtheme`, so the example's log gate catches them)

## From 1e-2 Task 5 (theming guide)
- **Mobile theme loading is unverified on a device.** `App::loadTheme` reads through `sdl3::readFile` (`SDL_LoadFile`, with Android assets and iOS bundle resources by relative path) and turns `watch` off, but no device test loads a theme file: the 1e-2 constraints forbid running on a device. Add theme files to `widgetbox_mobile_smoke`, verified only through `cmake -DJOB=android -P tools/ci/run.cmake` (the isolated emulator on port 5580), never a bare `adb`. The guide says the path is unverified. → Layer 4 or a 1d follow-up
- Hot reload polling cost grows with asset size (about 1 to 2 ms per MB per poll). A file-system watcher or an mtime pre-check could avoid re-reading unchanged large files. The guide advises `watch = false` or a larger `pollSeconds`. → out of scope (1e-2 decided on content polling)
- Out of scope for 1e-2, as decided in the plan:
  - DPI-aware SVG re-rasterising (theme SVGs are rasterised at 1 px per layout unit). → Layer 3, with SDF
  - Font hot reload (a changed font file only warns; restart to apply). → Layer 3 or later
  - ~~Theme assets packaged into the APK or app bundle (`wb_add_app ASSETS`).~~ → closed in 3g (`wb_add_app ASSETS`; icon, signing and store packaging stay Layer 4)
- Theme-file grammar has no arithmetic or `calc()`, so `Panel` padding is the literal `12` rather than `spacing-unit * 3`. → only if a theme author needs it

## From the 1e-2 final review
- Grid rows size to their content: `Grid::setColumns` takes column stretch weights, rows have none. Not a bug (seen while building the theme switcher). Row weights are a feature request. → Layer 2
- Theme images are decoded on the UI thread under the general image limits: a valid 64 M px PNG or JPEG decodes in about 4 to 5 s and 1.4 GB. A lower area limit for theme images (or decoding them off the UI thread) is a later decision. → follow-up, decide with Layer 3 asset work
- `readFileBytes` on Windows converts the UTF-8 path to UTF-16 (`_wstat64`, `std::ifstream` with a `wchar_t*` path) by hand. Nothing here builds for Windows; the MSVC CI job is the first to compile it. → check on the first MSVC run
- `sdl3::readFile` now reads through `SDL_IOFromFile` with `SDL_GetPathInfo` and `SDL_GetIOSize` checks instead of `SDL_LoadFile`. On Android and iOS a path `SDL_GetPathInfo` does not know is still tried as an asset or bundle resource. Like the rest of mobile theme loading (the Task 5 note), it is unverified on a device. → with the mobile theme smoke test
- `ThemeFileOptions::root` confines theme paths lexically; symbolic links inside the root that point outside it are followed. A real-path check needs per-platform code (or `std::filesystem`, which iOS 15 lacks). → only if untrusted themes become a use case
- `FontSystem::addFont` does not request a relayout: a Dropdown (and any text) measures with the new face on the next layout, which something else must trigger. → small, whenever convenient

## From the 1e-2 final re-review
- Parser: when an `@tokens` value starts with an unbalanced `(`, the rest of the file is skipped and only "expected '}'" is reported. Matches CSS; consider a line-limited recovery. → small, whenever convenient
- Diagnostics: paths quoted in "cannot read", "cannot load image", "import cycle" and "outside the theme root" are not clipped to 64 bytes; the docs slightly overstate this. → small
- `sdl3::readFile`: `reserve(size)` can throw when a caller raises `maxBytes` very high on a sparse file. Clamp the reserve or catch. → small
- `App::unloadTheme` returns false when called from `onDiagnostics` during the initial `loadTheme`, because the file is not registered yet. Document this, or register before the first parse. → small
- macOS: desktop `sdl3::readFile` now refuses paths that `SDL_GetPathInfo` does not know, so bundle-only relative resources are refused. tvOS is not in the mobile branch. → verify on first macOS push
- Windows root confinement compares path segments case-sensitively. It only ever refuses too much, never allows an escape. It also ignores trailing-dot and 8.3 names. → Layer 2
- `normalisePath` treats empty segments (`x//..//..//y`) differently from the OS. Confinement is still sound because the same string is opened. → small

## Layer 2a-1 follow-up dispositions
Every "Layer 2" item above, and the Layer 2 deferrals of the 1e-1 plan, with the stage that takes it. 2a-2 Task 8 updated the two rows 2a-2 took over in place and added 2a-2's own rows after the 2a-1 ones. 2b-1 Task 10 updated the two 2b rows in place and added the "From Layer 2a" items 2b-1 closed; the 2b-1 final fix wave added, last, its design-scope row. 2b-2 Task 8 added 2b-2's design-scope row after it. 2c-1 Task 10 updated the 2c rows in place and added 2c-1's design-scope row last. 2e-1 Task 10 updated the three 2e rows in place (multi-line editing; UAX #9 and UAX #14; UAX #29) with the 2e-1 plan's Disposition table; 2e-1's own items are in "From Layer 2e-1" below.

| Item (source) | Where |
|---|---|
| Reparent / insert-at-index; `attach` private (notes "Layer 2") | 2a-1 Task 1 (`insert`, `moveTo`) |
| `updateStyleTree` O(N*depth) (notes "Layer 2" performance) | Already done in the 1e-1 final wave (the inherited theme is passed down); no task |
| Any invalidation re-lays out the whole window (notes "Layer 2" performance) | 2a-1 Task 2 (measure/arrange caches, epochs) |
| `collectFocusable` calls `removalPending` per node (notes "Layer 2" performance) | 2a-1 Task 1 (`pendingRemoval_` flag) |
| Signal compaction and `connect` are O(n) (notes "Layer 2" performance) | 2a-1 Task 1 (amortised compaction) |
| A shaped-run cache; every paint reshapes (deferred from 1b) | 2a-1 Task 3 (`TextCache`) |
| Grid row weights (1e-2 final review, "Layer 2") | 2a-1 Task 2 (`Grid::setRows`) |
| `FontSystem::addFont` does not request a relayout (1e-2 final review, small) | 2a-1 Task 2 (fonts generation bumps the layout epoch) |
| Arrow-key selection inside a Radio group (1e-1 final review, "Layer 2") | Done in 2a-2 Task 4: arrows move and check within the group, Tab enters at the checked radio (an enabled, visible one) |
| Keyboard scrolling of a ScrollArea with no focusable descendant (1e-1 final review, "Layer 2") | Done in 2b-1 Task 3: the focusable viewport (`ScrollArea::setKeyboardScroll`, `KeyboardScroll::Auto` by default). An area that overflows with no focusable descendant is a Tab stop; a mouse or pen press on it, its scrollbars included, focuses it; while focused, unmodified arrows and the D-pad scroll it (modified keys are left to shortcuts). Item views are always focusable |
| Native popup windows (1e-1 Decisions, "Layer 2") | Decided in 2a-2: no. Menus, submenus, dialogs and toasts live in the window's overlay and are clamped into it (a menu taller than the window scrolls). Revisited at the 2c-1 plan (Decisions): still no; 2c-2's only borderless OS window is the drag preview. Closed. Unchanged by 2c-2's platform capabilities: `WindowKind::Preview` serves only the drag's ghost, and menus, dialogs and toasts stay in the overlay (2c-2 Task 7) |
| Editable ComboBox (spec section 7, 1e-1 finding 18) | Done in 2d-1 Task 5 (`ComboBox`: a `TextField` with a filtered drop-down `ListView` in a `Popup` that never takes focus; `ShowAll`, `Prefix` or `Contains` filters; `itemChosen` and `committed`; `setCustomTextAllowed(false)` keeps the text to the items) |
| Password fields, indeterminate ProgressBar, vertical Slider (1e-1 out of scope, "Layer 2") | Done in 2d-1 Task 3 (`TextField::setPassword`, `ProgressBar::setIndeterminate`, `Slider::setOrientation`, and an indeterminate `Checkbox` for mixed booleans, part `mixed`). A platform secure-input hint (no IME, a password keyboard) stays with the other text-input types in Layer 4 |
| Double-click timing from the platform (1e-1 out of scope, "Layer 2") | Done in 2b-1 Task 2: `PointerEvent::clicks` and `mods`, filled by SDL3 from the OS settings; where the platform does not count (touch, pen, hosts), the window counts within `Context::doubleClickInterval()` (touch keyed by pointer type, not finger id: each tap gets a new finger id) |
| Multi-line editing (1e-1 out of scope, "Layer 2") | Done in 2e-1 Tasks 3-6 (`TextEdit`, over a `TextDocument` from Tasks 1-2), shown as the editor shell's Console and Notes (Task 10) |
| Full Unicode bidi UAX #9 and line breaking UAX #14 (deferred from 1b, "Layers 2-3") | UAX #9: not in 2e, stays open, owned by the text module (`FontSystem`): TextEdit moves the caret in logical order and takes every x from `FontProvider::caretStops`, as TextField does, so pure right-to-left lines and FontSystem's script runs work; neutrals and digits inside an RTL run still reverse. A real UAX #9 needs the bidi class tables and a run splitter inside `FontSystem::shapeLine`, which TextEdit would inherit unchanged; it is the text module's work, not the editor's. UAX #14: 2e-1 Task 5 delivers the tailored subset TextEdit's wrapping needs (spaces, hyphens, CJK, no break before closing or after opening punctuation, emergency breaks at caret stops). Full UAX #14 (every class, for `TextOptions::wrap` in Labels) stays open, owned by the text module: it needs LineBreak.txt's tables, and TextEdit, which breaks from caret stops, inherits a fix unchanged. The README names both as known gaps |
| Full UAX #29 graphemes (1e-1 Decisions, with UAX #14) | Partly: TextEdit's movement, deletion and selection snap to `caretStops`, which apply FontSystem's existing subset, and Backspace removes a whole cluster (2e-1 Tasks 3, 4). The rules that need tables (Prepend, SpacingMark, Indic conjunct breaks) stay open, owned by the text module (`FontSystem`): TextEdit takes every x from `caretStops`, so it inherits a fix unchanged. The README names it as a known gap |
| Colour emoji; SDF/MSDF glyphs (deferred from 1b, "Layers 2-3") | Layer 3 (game kit); unchanged |
| Windows root confinement compares case-sensitively, ignores trailing dots and 8.3 names (1e-2 final re-review, "Layer 2") | Done in 2d-1 Task 8 (`path.hpp`: lexical helpers with an explicit `PathStyle`, so Windows rules are tested on every host; `isPathWithin` compares ASCII case-insensitively, trims trailing dots and spaces, and refuses device names, streams, 8.3 short names, NUL bytes, `\\?\`, `\\.\` and `\??\` prefixes; ThemeFile roots go through it, `ThemeParseOptions::pathStyle`) |
| Release note: ScrollArea translates children instead of re-arranging (1e-1 final re-review) | 2a-1 Task 2 relies on it (stored arrange rects shift too); stays a release note |
| Menu bar, context menus, accelerators, submenus, checked and radio items, separators, keyboard navigation, command binding (design 2a scope) | Done in 2a-2 Tasks 1-3 (`Popup` chains, `Menu`, `MenuBar`, `Widget::setContextMenu`) |
| Toolbar (design 2a scope) | Done in 2a-2 Task 4 (`Toolbar`, `ToolButton`) |
| Splitter (design 2a scope) | Done in 2a-2 Task 5 |
| Modal dialog (design 2a scope) | Done in 2a-2 Task 6 (`Dialog`, the window's modal stack, `showMessage`) |
| Notifications (design 2a scope) | Done in 2a-2 Task 7 (`notify`, `Toast`) |
| Where 2a-2 lives (design section 6.1 puts editor widgets in `widgetbox::editor`) | Decided at the 2a-2 preflight: all of 2a-2 is in `widgetbox::core` (core routing calls Menu and the modal stack); `widgetbox::editor` stays reserved, decided at the 2c/2d preflight. Ruled in the 2c-1 plan (Decisions, "Packaging"): docking lives in `widgetbox::core` too (the dock drag runs through core's drag session and input routing and needs the core hook `Widget::childDetached`); the target stays reserved, now only for 2d's widgets, decided at the 2d preflight (default: core). Ruled in the 2d-1 plan (Decisions, "Packaging"; confirmed at its preflight, P2, against design section 6.1): all of 2d is in `widgetbox::core` (`wb::sdl3::FileSystem` and `App::fileSystem` in `widgetbox::sdl3`), and with no users left the reserved `widgetbox::editor` target is retired: none is created, README says the editor kit is in core; the optional code module stays a separate `widgetbox::code` (2f). Closed |
| Press-drag-release menus (2a-2 out of scope) | Done in 2c-1 Task 3 (a press on a MenuBar title or a context-menu press hands its capture to the opened Menu; releasing over an enabled item activates it) |
| Toolbar overflow menu; until then a fully clipped ToolButton cannot be reached from the keyboard (2a-2 Task 4 ruling) | Done in 2c-1 Task 3 (`ToolbarOverflow`: the items that do not fit are hidden, the chevron's menu lists their commands; reached with the arrow keys, opened with Enter, Space, Down or a click) |
| Splitter keyboard resizing (2a-2 out of scope) | Done in 2c-1 Task 2 (`focusHandle`, `setTabStop`, arrows by `kKeyStep`, PageUp/PageDown by `kKeyPageStep`, Home/End; the focused handle's `Splitter::handle:focus`) |
| Touch long-press context menus (2a-2 out of scope) | Done in Layer 4b (a touch hold arms on the target or an ancestor with a context menu, opens it at the deadline or at the lift when a drag source is pressed; [gestures guide](../../guides/gestures.md) section 9) |
| Toast enter and exit animations (2a-2 out of scope) | Layer 3 |
| Dialog dragging and resizing (2a-2 out of scope) | Done in 2d-1 Task 7 (`Dialog::setMovable`, `setResizable`, `setCardSize`, `resetPlacement`; the grip part; Escape restores the card); the file dialog is movable and resizable |
| A per-command "works under a modal" opt-in: while a modal is open, application- and window-scoped bindings (F10 and the Alt mnemonics too) do not fire (2a-2 Task 6 ruling) | Only if an application needs one; none planned |
| The Splitter "item 4" test does not discriminate (From Layer 2a) | Done in 2b-1 Task 1: rewritten with the second pointer in a capture outside the Splitter |
| One throwing `finished` handler skips the other lost dialogs (From Layer 2a) | Done in 2b-1 Task 1: each dialog's handler runs in its own try, errors go through `Context::deferError` |
| The Menu key and Shift+F10 in virtualized views (From Layer 2a) | Done in 2b-1 Task 8: an item view opens its context menu at the current row (`Widget::showContextMenuAt`); with no current row it declines and the window's fallback opens it below the view |
| Uneven fluent `onX` signal helpers (From Layer 2a) | Done in 2b-1 Task 1: every public widget `Signal` has an `onName` helper returning the declaring class, re-declared by built-in subclasses (Toast, Splitter, Menu swept) |
| Virtualization core, tree view (design 2b scope) | Done in 2b-1 Tasks 5-9 (`ItemView`, `ListView`, `TreeView`; models, selection, the second layout round) |
| Table, thumbnail grid, drag and drop (design 2b scope) | Done in 2b-2 Tasks 2-7 (`TableView` with a sticky header and sortable, resizable, movable columns; `GridView` with marquee selection; the drag session, item views as sources and targets, drags between windows, files and text from the OS). Dragging out to other apps is not in Layer 2 (design section 6); a borderless OS preview window outside every window → done in 2c-2 Task 3 (a `WindowKind::Preview` window of `DragOptions::previewSize` follows the pointer outside every window where the platform has `previewWindows` and `moveWindows`; tag `DragPreview.window`) |
| Dock spaces, tab stacks, splits, drop targets, floating, layouts as text (design 2c scope) | Done in 2c-1 Tasks 4-9 (`TabBar`, `TabView`; the `DockLayout` model and its text format; `DockSpace`, `DockArea`, `DockStack`, `DockPanel`; drag to dock with zones, markers and a preview; in-window `DockFrame` floats and dock back; `saveLayout`, `restoreLayout`, `setDefaultPlacement`), shown in the `widgetbox_editor_shell` example (Task 10). Tear-off into OS windows, re-docking across windows, the platform capabilities, the Wayland mode and multi-display restore → done in 2c-2: capabilities, window kinds and close requests (Tasks 1-2), the session outside windows (Task 3), tear-off (Task 4), re-docking, the pick mode and the Wayland path (Task 5), layouts with OS windows across displays (Task 6), the editor shell, the mobile smoke's dock and the docs (Task 7); the real Wayland session is a manual check ("From Layer 2c-2") |

### 2a-1 final-review residuals (→ 2d-2, the task that adopts UndoStack for the inspector)
- A command removed from its registry while bound by an UndoBinding keeps its rewritten "Undo …" label; rebinding that removed command can stack the prefix. Restore the base label in the `removed` handler. → done in 2d-2 Task 5 (the `removed` handler gives the command its bind-time label back; its enabled state stays)
- `~State` in undo.cpp releases Undo and Redo in one try block; a throwing `changed` handler on Undo skips the Redo release (stale label). Release each in its own try. → done in 2d-2 Task 5 (each command, and its label and enabled state each, released in its own try, also when the stack is destroyed first; preflight P10)

## From Layer 2a

- Mnemonic underlines (MenuItem, MenuBarItem) are drawn 1 unit thick, 1 unit below the baseline (the font ascent): `FontMetrics` has no underline position or thickness. Take them from the font's underline metrics. → Layer 3 (text)
- The cursor reverts to Arrow while a captured drag (a Splitter handle) leaves the widget's bounds, because the cursor follows the hovered widget. The capturing widget should own the cursor for the whole drag. → done in 2c-1 Task 1 (while a mouse or pen holds a live capture its window shows the capturer's cursor; `refreshCursor()` applies to the capturer)
- A keyboard-reachable overflow menu for the Toolbar: today a button clipped away entirely is skipped by the arrow keys and Tab. → done in 2c-1 Task 3 (`ToolbarOverflow`)
- Manual check on Linux hardware: whether SDL3 sends an `SDL_EVENT_TEXT_INPUT` for a plain Alt+letter. If it does, an Alt binding (a menu bar mnemonic) fired with a TextField focused would also type the letter. TextField lets Alt+letter through to the bindings, but the text event is separate. → manual check (no CI covers it)
- The Splitter handle loses its hover fade-out: on un-hover it snaps to the resting style instead of animating out (cosmetic, documented in splitter.hpp). → done in 2c-1 Task 2 (the last lit handle keeps the animated part style until its transition ends; moving straight from one handle to another still snaps the first, documented)
- The Splitter "item 4" test (test_splitter.cpp, "a second pointer pressing a gap does not delay the end of a drag that lost its capture") does not discriminate: `setEnabled(false)` also drops the second pointer's capture, and nothing reads Pressed. Rewrite it with the second pointer in a separate capture that the disable does not drop, or delete it. → done in 2b-1 Task 1
- One throwing `finished` handler skips the other dialogs lost in the same `onSubtreeUnavailable` (input.cpp, the `modalLost` loop). Route the error through Context's deferred-error mechanism (`rethrowDeferred`) so every dialog is told. → done in 2b-1 Task 1
- With a Dropdown list open above a Menu, focus can stay null: the routing fallback looks only at the topmost open popup. Needs a non-menu popup opened above a menu, which nothing in 2a does. → 2d (if form widgets are ever embedded in menus). Ruled in the 2d-1 plan: not reached (no 2d widget opens a popup inside a Menu; the ComboBox, ColorButton and file dialog open theirs from the window's overlay); stays open, "if form widgets are ever embedded in menus"
- hoverWithinChanged can go stale after a same-window moveTo that keeps the hover inside the moved subtree (documented in widget.hpp). 2c drag-to-dock reparents panels under the pointer: have `reparent` recompute the two chains. → done in 2c-1 Task 1 (a same-window `moveTo` that keeps the hover inside gives false to the old chain below the common ancestor, then true to the new one)
- childClipRect clips all of a widget's children alike, not one child at a time, so a 2b table's sticky header must be a sibling of a clipping viewport, not a child of it. → done in 2b-2 Task 2 (`TableView` = `TableHeader` + `TableBody`, siblings placed with `arrangeCached`)
- The Menu key and Shift+F10 open the context menu below the focused widget; a virtualized view, where one focused widget stands for many rows, should handle those keys itself and `showAt` the row's rect. → done in 2b-1 Task 8
- Fluent signal helpers are uneven: Popup has `onClosed` and Dialog `onFinished`, but Toast `closed`, Splitter `sizesChanged` / `handleMoved` and Menu `aboutToOpen` / `navigateOut` have no `onX` helper. Decide and sweep once. → done in 2b-1 Task 1

### 2a-2 final re-review residuals
- (2c) A cross-window `moveTo` aborted after an open Dialog was rejected leaves it visible but closed in the old window; hide it on that abort path. → done in 2c-1 Task 1 (each such Dialog still closed is hidden; one a handler re-opened stays open)
- (2c) A Splitter drag or `setSizes` while a stretch pane is hidden saves the visible panes' sizes, so the re-shown stretch pane can land at its minimum. Revisit with docking's maximize/restore. → done in 2c-1 Task 2 (a pane shown again gets its desired size back, the other visible panes giving way in proportion; docking's maximise hides no splitter pane)
- (any) test_menu_bar.cpp hand-declares `wb::detail::routedKey()`; include the internal header instead so the return type is checked. → done in 2c-1 Task 1 (`menu_detail.hpp`; core tests get `src/core` as a private include directory)

## From Layer 2b-1

Accepted behaviours (documented, not defects):
- A tap that stops a kinetic fling clicks and selects nothing: while flinging, the ScrollArea claims touch (`claimsPointerAt`), so the tap reaches no child (preflight P7).
- A ScrollArea that stops qualifying for keyboard scrolling (its content now fits, or a focusable descendant appears) keeps focus until focus moves.
- A ScrollArea's inset focus ring is drawn under its content, so opaque content covering its edges hides it (P5; theming.md section 4).
- Rows have one height per view; variable row heights are out of scope.
- Rows have no style transition: a recycled row must not fade from another row's look (P13; theming.md section 2).
- A tree `reset` keeps the remembered expansion (ids are stable across a reset); `setModel` forgets it. A host that resets to unrelated data collapses explicitly.
- Offsets and row boxes are floats in layout units: past about 4 x 10^5 rows of 20 units (2^23 units) rows lose sub-unit placement, and past about 8 x 10^5 they jitter by whole units. The 100 000-row target is exact. → out of scope (a float-unit layout system)
- ~~Touch double-tap counting is keyed by pointer type, not finger id, so two fingers landing near-simultaneously within 16 units and the interval count as a double tap. Rare.~~ → done in 4a Task 1 (`clicks` is counted per touch finger id; mouse and pen as before)
- Enumerators avoid X11's `None` macro: `SelectionMode::NoSelection`, `ViewItem::Branch::Leaf` (2b-2 uses `SortOrder::Unsorted`, `DropAction::Ignore`).
- `currentChanged` is `Signal<std::optional<ItemKey>>`: `nullopt` when the current row goes from some to none (a reset, the last row removed, the model cleared).
- Only unmodified arrow keys scroll a focused ScrollArea, so shortcuts with modifiers bubble; a press on a focusable ScrollArea's scrollbar focuses it, as desktop toolkits do.
- A no-op user scroll (the wheel at an edge) still stops a fling. Harmless.

Residuals (parked during 2b-1):
- `Context::setDoubleClickInterval(0)` still counts Downs at the same instant (the prune keeps entries with `now - time > interval`). Use `>=` if 0 should disable counting. → done in the 2b-1 final fix wave (`>=`; 0 turns the window's counting off)
- Click-count test gaps: pen keying, a mouse then a touch at the same spot (expects 1), touch and pen `mods` in the SDL3 translation, and mixed platform and window counting across a button change. → small
- `TreeStore::move`: a `bad_alloc` while attaching leaves the item live but without a parent. Only on allocation failure. → done in 2b-2 Task 1 (`move` allocates before it detaches, so a failure leaves the item where it was)
- ItemView: a bind pass interrupted by user code defers the delegate rows' reorder (Tab order) by one pass, and a reorder in round 2 costs one more cached relayout. → small
- TreeView: each model insert or remove costs O(the parent's shown subtree + the later rows), so streaming n children one at a time into a large expanded node is O(n x rows). Batch inserts (documented in tree_view.hpp). An incremental row index would fix it. → not needed by docking (2c-1); stays open for 2d's file browsers, if a host needs it. Ruled in the 2d-1 plan: not needed by 2d (the file dialog lists a folder in a `TableView`, no tree; a host's lazy folder tree inserts a folder's children in one `childrenInserted` from its `expanding` handler, the documented fast path); stays open, only if a host streams single inserts into a large expanded node
- Two wording nits in Task 3 (the `KeyboardScroll` header comment and a scroll test comment). → small

From the 2b-1 final review (structural, for 2b-2):
- ItemView cannot be told "rows reordered, keys unchanged", and `keysAreIndices` ties two properties together (keys shift with rows; contiguous rows are contiguous keys). A sorted TableBody whose keys are model rows would either shift keys by view index or never shift them, and a re-sort can only be an `itemsReset`, which drops the selection and the current row. `itemsReordered` must also mark bound items stale and emit `currentChanged` only if the current key changed. Split the flag (`keysShiftWithRows()` with a protected `shiftKeys(first, delta)`, and `contiguousKeys()` for the Shift-range fast path) and add a protected `itemsReordered()` that keeps the selection and re-derives the current row, anchor and presses from their keys. → done in 2b-2 Task 1 (`keysShiftWithRows()`, `contiguousKeys()`, `shiftKeys`, `itemsReordered`, public `keyOfIndex`)
- A model move (`TreeStore::move`, or any remove plus insert) collapses, deselects and moves the current row off the moved item in TreeView, because `TreeModel` has no move signal and the removal forgets the subtree's expansion and selection. Add `TreeModel::childMoved` (old parent and index, new parent and index), emitted by `TreeStore::move`, and have TreeView splice the shown subtree without forgetting, keeping its selection and current key (sharing the `itemsReordered` primitive above). The removal side should leave ItemView's books with an empty removed-keys span (nothing forgotten); the fallback, if a move signal is not added, is for TreeView to remember expansion and selection across a remove-then-insert of the same key within one dispatch. Tree drag and drop depends on it. → done in 2b-2 Task 1 (`TreeModel::childMoved`, emitted once by `TreeStore::move`; TreeView splices the shown subtree in all four cases)

From the 2b-1 final re-review:
- `ItemView::setDelegate` focuses the view first (blur/focus handlers run) and then continues without a gone or generation check; a handler that calls `setDelegate` again is overridden by the outer call. → small
- No test covers a cross-window `moveTo` where a handler moves the new parent back into the old window and then checks `focusWithinChanged`. Low risk (focus is dropped first). → small

## From Layer 2b-2

Release notes (Task 8 carried them into the README):
- `wb::Event` gained `OsDropEvent` (Task 7): code that `std::visit`s an `Event` exhaustively must handle it. Widgets never receive it (the drag session does).
- `ItemView::keysAreIndices()` became `keysShiftWithRows()` and `contiguousKeys()`, with `shiftKeys` and `itemsReordered` for subclasses whose keys move independently of their rows, and a public `keyOfIndex` (Task 1).
- `TreeStore::move` emits `TreeModel::childMoved` once instead of `childrenRemoved` then `childrenInserted` (Task 1).
- `TableColumn`'s `less` and `delegate` have default member initializers (Task 8), so designated initializers may leave them out under Clang's `-Wmissing-designated-field-initializers`.

Accepted behaviours (documented, not defects), from Task 7:
- `sdl3::Platform::windowAt` cannot read SDL's window stacking order: where windows overlap it prefers the keyboard-focused one, otherwise the first by id, which may be the one behind. → done in 2c-2 Task 2: the Platform keeps a raise sequence per window (mapped, shown, focused, `raiseWindow`) and `windowAt` answers the most recently raised, skipping Preview windows; a window another app raised without a focus change is not seen (accepted)
- ~~Window positions are each window's SDL position times its own factor, so across displays with different scales the "screen logical" space is not uniform; a cross-window drag between such displays may land a few units off.~~ Understated (the final review found it hundreds of units off on Windows per-monitor DPI) and fixed in the final-review wave: `windowOrigin` and `windowAt` use one global desktop space (SDL's global window coordinates) and `windowScale` gives each window's desktop units per logical unit; the session maps local offsets with the window's own scale. Done.
- An OS drag is not cancelled by Escape (the OS owns it), carries no modifiers, sets no cursor and shows no preview. SDL drop events with `windowID` 0 (an app-level open request such as a file opened from the macOS Dock) are not translated.

Accepted behaviours (documented, not defects), from Tasks 1-6:
- A shifted current key emits `currentChanged(newKey)` once, as a ListView insert above the current row does, so a sorted table emits it when a row is inserted above the current one (Task 1).
- A current row inside an item moved under a parent that is not shown moves as on a removal (to the nearest shown row), since `TreeModel` has no parent query (Task 1).
- A model reset while sorted keeps the sort column and sorts the new rows (Task 3).
- The grid's marquee works only in `SelectionMode::Multi`; Escape cancels it and restores the selection the press found (Task 4).
- A drag auto-scrolls only the scroll area under the pointer; `~Context` ends a drag without calling `finished`; a quick touch swipe on a table header pans the body 1:1, without a fling (Task 5).
- In `NoSelection` mode an item view drags the pressed row; a touch long press on an unselected row selects it first; while drops are enabled, an item view's own `DropHandler` is not asked; a drag start aborts when user code changes the rows meanwhile; the painted drop indicator can lag the rows until the next Move (the position a drop reports is always read again at the release) (Task 6).

Residuals (parked during 2b-2):
- A `DropHandler` on an item view with drops disabled whose `over` accepted and then refuses at a later Move gets no `leave` (`handlerTarget_` is reset at each `dragOver`), so a host-drawn indicator can stay until the drag ends. Call the handler's `leave` when an accepting over turns into a refusal. → small. Done in the final-review wave (I3).
- Two long comment lines to reflow (`widget.hpp`, the `setDragSource` comment; `drag_drop.hpp`, "Starting"). → small. Done in the final-review wave (M11).

Final review (fixed in the final-review wave): an active drag's `DraggedItems` keys follow model changes in the source view (a reset cancels the drag); one global desktop space for cross-window drags (`windowScale`); the `DropHandler` leave above; `TableView` forwards `setSelection`, `clearSelection`, `scrollToIndex`; Escape cancels a header column drag or resize and a grid marquee (on Escape a window asks the widgets holding its pointers `Widget::cancelPointerGesture()` before focus routing); Android Back and gamepad B cancel a drag; a sorted table's default filter refuses own-row reorders; a row drag of a drag-enabled item view wins over a drag-source ancestor (the session skips the ancestor; a touch Down stays unconsumed so outer scroll areas still pan); without window positions an Up or Cancel reported by another window cancels the drag; header drags auto-scroll the body; one place for the auto-scroll constants and edge test (`ScrollArea::kAutoScrollFrame`, `kAutoScrollMaxStep`, `nearAutoScrollEdge`); `DragOptions::finished` takes a `DragResult` (action, window, desktop point).

Accepted limits after the final review:
- A tree drag's keys drop items removed from the model only while their rows are shown: an item removed while hidden under a collapsed parent stays in `DraggedItems::keys` (TreeModel has no "contains" query). Hosts check their own data at the drop. → not needed by docking (2c-1); stays open for 2d, if a tree model grows a membership query → done in 2d-1 Task 2 (`TreeModel::hasItem`, default nullopt, answered by `TreeStore`; a TreeView whose model answers prunes removed keys from its expansion and selection, shown or not, and a running tree drag drops them from `DraggedItems::keys`)
- A drag whose keys all leave goes on with an empty `DraggedItems::keys` (the drop sees none) rather than cancelling; the drag's text stays the snapshot from its start (documented on `DraggedItems`).
- Without window positions (Wayland, embedded hosts) a release another window reports cancels the drag (`finished` gets Ignore, `window` that window); the drag never targets it. Re-dock on Wayland needs the OS drag path or a dedicated mode. → done in 2c-2 Task 5: the pick mode (`DockSpace::beginDockTo`, a sticky drag from Task 3): a tab or tab strip dragged out of an OS float without window positions continues as it, and "Dock To..." and "Dock Back" in the tab menu re-dock on every platform; manual Wayland check in "From Layer 2c-2"
- Non-modifier keys (shortcuts, the context-menu key) still act during a drag; a Menu opened mid-drag takes no part in it, and Escape cancels the drag first (the menu stays open until the next Escape).
- `DragResult::window` is the window whose area holds the end point; with a capturing platform and no window positions, a release over another window reports null (outside the origin) or the origin.
- Per-window modality: a Dialog in one window refuses drops behind it, while another window without a modal still takes drops (as for ordinary input).

## From Layer 2c-1

Accepted behaviours (documented, not defects), from Task 3 (press-drag-release, toolbar overflow):
- The `kDragThreshold` rule (a release activates only after the pointer moved more than 4 units since the press) applies to every press handed to a Menu, MenuBar titles included, not only to context menus as Decisions state. With the built-in metrics a title is always more than 4 units from any item; a theme with no menu gap or padding and a press at a title's bottom edge may need a slightly longer move.
- The handover is generic: any Menu opened from a pointer Down handler (not only MenuBar titles and context menus) takes the press. The pressed widget then gets `PointerAction::Cancel` instead of the Up and its click, so a host widget that opens a Menu on Down and expects its own click no longer gets it. Release-notes item. → in the README's 2c-1 release notes (final-review wave, M4)
- `Toolbar::overflowItems()` entries may be stale between an item's removal and the next layout.

Accepted residuals from the 2c-1 per-task reviews:
- A Splitter without a tab stop (`setTabStop` off, the default) that was focused through `focusHandle` is not restored by `focus()`; `focusHandle` is the way back. Task 2.
- The dock end-of-drag hook (`DockSpace::dragEnd_` on `detail::DragEndHook`, dock_drag.cpp) is connected once per Context, at the DockSpace's first dock drag, and kept (a ScopedConnection, gone with the DockSpace). Task 7.
- A per-position `tooltipAt` hook (a widget answering a tooltip for the point under the pointer; TabBar follows the hovered tab through its own tooltip text instead) is deferred. → 2d → done in 2d-1 Task 1 (`Widget::tooltipAt` returning a `TooltipSpot` of text and anchor; TabBar answers per tab, item views answer the full text of an elided row or cell; the tooltip opens through the new `Popup::openNear`, the anchor hook 2e's caret pop-ups reuse) → done in 2e-2 Task 5: `TextEdit::openPopupAt` opens popups through `Popup::openNear` at a document position and tracks them through scrolls and edits, re-placing them with the new non-raising `Popup::moveNear`
- A state restorer delivered at `addPanel` or `setStateSaver` (a pending restored state) that removes the DockSpace destroys the panel before the call returns its reference: the documented hazard class of user code removing its own container from a handler (dock.hpp, `setStateSaver`). Task 9.
- `DockPanel` derives from `BoxLayout` without `setSpacing` or `setPadding` (Row, Column and Panel declare them): a panel's content wants a `Column` with spacing and padding inside it (the editor shell's Inspector does). → small, if hosts ask
- A press on a tab selects it before a drag starts (mouse on the Down), so a dock drag of a background tab that is cancelled with Escape leaves that tab current (the layout's `current=` changed). As TabBar documents; the editor shell's Escape check drags the current tab. Task 10.
- `Splitter` (from before 2c) does not re-declare `setTooltip` returning `Splitter&`, so `split.setTooltip(...)` cannot chain into Splitter calls; every class new in 2c-1 does (final review, M2 check). → small, with the next Splitter change

Carried to 2c-2:
- The cursor is per Context on desktop platforms (one mouse), so the capturer lookup that decides the cursor (cursor ownership, Task 1) must be Context-wide once a drag or a frame move spans OS windows, not per window. → done in 2c-2 Task 3: `Window::cursorCapturer()` looks up a live mouse or pen capture in every window of the Context, so another window's hover does not take the cursor; test_input.cpp "a pointer capture owns the cursor across windows"
- A dock drag released over another window of the Context should map its point through `DragResult::desktopPos` into that window; 2c-1 floats in the origin window at `pos` (the origin window's units), and a release reported by another window without known positions is cancelled. → done in 2c-2 Task 4: `dockDragFinished` maps the end point into the DockSpace's window through `desktopPos` and the main window's origin and scale before a frame is placed; without positions a drag out of an OS float ends in the pick mode (Task 5), never a frame at an unmapped point; test_dock_os.cpp "a non-detachable panel dragged out of an OS float lands in a frame at the mapped point"
- DockStack's end-of-drag callbacks (a tab drag and a whole-stack drag) capture the stack. If a host moves the stack's bar out during a dock drag and the stack is destroyed before the drag ends, the callback reads the freed stack. No test reaches it, and hosts never touch a DockStack's internals. 2c-2 reworks these drag paths: capture the DockSpace and the panel ids instead. → done in 2c-2 Task 4: both callbacks hold the DockSpace's lifetime handle (cleared by `~DockSpace`), the panel ids, the drag's origin window id and the whole stack's size taken at the drag's start, never the stack; test_dock_os.cpp "destroying a stack during its dock drag is safe" (ASan, both drags)

Task 10 (the docked editor shell): `examples/editor_shell` shows the DockSpace with Unity's default panels, a Window menu, Save, Load and Reset Layout (`SDL_GetPrefPath("WidgetBox", "editor_shell")` + `layout.wbdock`; the smoke run keeps the text in memory) and the toolbar in a narrow panel with its overflow menu. Its smoke run drives docking with queued real input. No library API was missing.

## From Layer 2c-2

- Raise on rest (2c-2 Task 5) is driven by the dock areas' `dragOver`/`dragLeave`, because the drag session tells no one which window the pointer is over. So (a) resting over a part of a window with no dock area (the main window's header, menubar or status bar) never raises that window, and (b) after an area refused the drag (its `dragLeave` cannot be told from leaving), moving onto such a part of another window, or outside every window, still raises the refused window `kDockRaiseDelay` later. Future: an internal "window under the drag changed" hook in the session (drag_drop.cpp, like `detail::DragEndHook`) that the DockSpace listens to: raise per window under the pointer, forget on a real change. Every OS float is fully covered by its DockArea, so only the main window's chrome is affected today.

Manual checks (for the user's machine; never run by an implementer, who uses `SDL_VIDEODRIVER=offscreen` only):
- **Wayland session** (`widgetbox_editor_shell` under a Wayland compositor, SDL's `wayland` driver): tear off Inspector by dragging its tab out of the window (a compositor-placed window opens with it); drag its tab out of that window into the main one (the pick mode starts: the main window's targets show without a button held); click the Scene stack (docked there, the float window gone); tear it off again and use Dock Back, then again and Dock To... from the float's tab menu (click a target); tear it off and close the float window (Inspector closes; Window > Inspector shows it again); tear it off, Save Layout, Reset Layout, Load Layout (the float comes back, placed by the compositor). Not yet run.
- **Windows** (the first MSVC run): check that `SDL_GetGlobalMouseState` (`Platform::globalPointerPos`) answers in the same global desktop space as `SDL_GetWindowPosition` (`windowOrigin`) on a per-monitor-DPI setup with two displays of different scales; the SDL test "globalPointerPos answers the pointer in the desktop space" only checks the offscreen driver. No dock path uses it (2c-2 Decisions "Capabilities"), so a mismatch affects only hosts. Not yet run.

Accepted residuals from the 2c-2 per-task reviews:
- If a platform answers a Preview window's id from `windowAt`, the drag falls back to the origin window (core cannot see what lies below the ghost), and the Preview-drag test does not pin where such a drag lands. `wb::sdl3::Platform` never answers a Preview window, and the ghost is never under the pointer, so the path is defensive. Task 1.
- `sdl3::Platform::setPointerCapture(id, false)` refuses an unknown id (returns false and asks SDL nothing), even though releasing is otherwise unconditional; the session only releases ids it captured. Task 2. (The overlong `sdl3.hpp` `windowAt` comment line from the same review was rewrapped in Task 7.)
- A sticky drag (the pick mode) is cancelled on focus loss to another app only when the host routes its events through `Platform::processEvent`; other embedders call `ctx.cancelDrag()` themselves (docs/guides/embedding-sdl3.md, section 5). Task 3.
- Dragging the only panel (or the whole tab strip) of an OS float over no target on a platform without `moveWindows` keeps the window where it is (the reconcile reuses it); with `moveWindows` it moves to the release point. Tasks 4 and 5.
- `DockSpace::saveLayout` is const and refreshes only the copy it writes from the live windows; the live model is synced from the windows before a platform swap (`Context::setPlatform`), where it is used. Task 6.
- A window kept by a restore is not resized when no desktop point is known (no window positions and no `desktop` in the text): `Window::setScreenRect` needs a position. Task 6.
- The rule "a float holding a panel that is not detachable is a frame" (Task 6 review M2) applies at restore time only, to floats with no window yet: a programmatic `dockPanel` can put a non-detachable panel into a live OS float, which keeps its window (the drag path refuses it, Task 5). Task 6.

Parked from the 2c-2 final review:
- (Fixed at merge) `Context::setPlatform` called from a handler that runs while a window is destroyed (its drag, blurred or popup hooks) now throws `std::logic_error`, so that window's OS window is destroyed on the platform that created it.
- M5: the ghost of a dock drag (top-left at the pointer plus (12, 16)) does not show where the torn-off window opens (release minus `DockFrame::kGrabOffset` (20, 12)), so the window appears (32, 28) units (times the scale) up and left of the ghost. Not fixed: placing the ghost at pointer minus `kGrabOffset` puts the Preview window under the pointer, which the plan's Decisions ("Window kinds": "never placed under the pointer") rule out, since a real OS may then report the pointer to the ghost (the path the final review declined to probe). It needs a plan-level decision (a ghost offset in `DragOptions`, or the window opened at the ghost's point instead) and a real-session check of pointer routing over a not-focusable window. → a later layer, with the X11/Windows real-session checks

Rulings in force (2c-2):
- Closing an OS float window closes its panels (`FloatClose::ClosePanels`, the default, as in Unity); `FloatClose::DockBack` docks them back instead. Final review I1: under ClosePanels a panel that is not closable, or whose `canClose` refuses, docks back (as Dock Back does) and the window goes. Final review I3: `ctx.destroyWindow` of an OS float window parks its panels as closed without asking `canClose` (internal `detail::WindowGoingHook`, emitted by `Context::destroyWindowNow` before the window's widgets go, never by `~Context`); each emits `closed` at the DockSpace's next afterLayout, and `showPanel` brings it back.
- Only docking outside the maximised stack un-maximises (2c-1's rule, unchanged by OS floats): a drop into the maximised panel's stack keeps the maximise.
- `widgetbox_editor_shell` saves its layout to `SDL_GetPrefPath("WidgetBox", "editor_shell")` + `layout.wbdock`; its smoke run keeps the text in memory and never writes the user's preferences.

Task 7: `widgetbox_editor_shell` makes Inspector, Console and Project detachable and adds Window > Dock To... (the pick mode for the active panel). Its smoke run (offscreen, positions read back with `windowOrigin` after frames show the windows) tears Inspector off by queued input (a preview window shows outside the main window), drags it back from its window onto the Scene stack (the drop overlay shows in the main window), tears it off again, saves the layout, closes the window through `Window::requestClose` (Inspector closes), loads the layout (the window is back), docks it with Dock To... and a click on the Project stack, and checks that Escape in a tear-off drag leaves only the main window. `examples/embedded` routes close requests through `requestClose()`. The mobile smoke app has a two-panel DockSpace and logs `dock-ready` (screen pixel points: on Android the SDL surface starts below the status bar, so the app adds `SDLActivity.mSurface.getLocationOnScreen` through JNI; the first run without it pressed the label above the tabs) and `dock=split`; tools/mobile/android_smoke.sh injects the long-press drag through its `adbx` helper with `input motionevent` and a 1 s hold. (Task 7 first tried `input draganddrop` where the image had it; on the API 33 image it never docks, since it holds only the system long-press timeout, 400 ms by default, under `kLongPressSeconds` 0.5 s, so its first move reads as a swipe (inferred, not traced), and every run spent 20 s on it. The final review wave dropped it.) The app reads the surface's screen position once per geometry change, not every frame. ios_smoke.sh waits for `dock-ready` (the drag is on the manual iOS checklist). No library API was missing.

## From Layer 2d-1

Done (plan `docs/superpowers/plans/2026-10-25-layer2d-editing-widgets.md`): the per-position `tooltipAt` hook with `Popup::openNear` (Task 1), `TreeModel::hasItem` (Task 2), password fields, an indeterminate Checkbox and ProgressBar and a vertical Slider (Task 3), `NumberField` and `DragLabel` with locale-free number text (Task 4), the editable `ComboBox` (Task 5), `ColorPicker` and `ColorButton` with `ColorF`, HSV, hex and `Painter::fillGradient` (Task 6), movable and resizable dialogs (Task 7), `path.hpp` with Windows rules (Task 8), the `FileSystem` adapter (`MemoryFileSystem` in core, `wb::sdl3::FileSystem` and `App::fileSystem` in the SDL3 module, the `showSystemPicker` hook) (Task 9), and WidgetBox-drawn file open, save and folder dialogs (Task 10). Task 11 put them in the editor shell (a Transform form, Open... and Save As...), the theme switcher and the mobile smoke app, with `docs/guides/editing-widgets.md`. The property grid, inspector adapters, dragging an asset onto a field and the UndoStack residuals above are 2d-2.

- A gamepad cannot edit the colour area: A does nothing on it, the D-pad moves focus, B cancels the ColorButton's popup, so a gamepad user can open the popup and pick a swatch, but every other close is a cancel. Open: the spec is silent on gamepad colour editing (2d-1 Task 6 review, finding 4). A fix would make A on the area (or in the popup) commit, `close(true)`, and let the D-pad move the marker while the area is "engaged".
- Gradient fills (`Painter::fillGradient`, the colour picker's area, strips and alpha ramps) were checked only on Vulkan (Linux). Metal and D3D12 need a CI or manual check that the per-vertex colours interpolate the same way (2d-1 Task 6).
- An indeterminate ProgressBar that is hidden stops its repaint timer at the timer's next tick, not inside the hide (no hide hook in core; accepted and documented in widgets.hpp, 2d-1 Task 3).
- Out of scope, recorded by the plan: a system picker implementation and file dialogs designed for phones (Layer 4, through `FileSystem::showSystemPicker`); platform text-input types (numeric and password keyboards, no IME for password fields; Layer 4); an eyedropper (no platform call reads the screen); pointer warping for endless scrubbing (no platform call, and Wayland forbids it); thumbnail and icon views in the file dialog (`FileDialogOptions::folderIcon` and `fileIcon` give its rows icons; a host composes an asset browser from `GridView`); a background listing worker in `wb::sdl3::FileSystem` (it lists on the UI thread; a host can wrap it).
- `wb::sdl3::FileSystem` on phones: `places()` holds only what SDL answers, often just `/` (SDL 3.4's Android `SDL_GetUserFolder` is unsupported), which an Android app generally cannot list, so a host passes `FileDialogOptions::startDirectory`. A place for the app's own storage (`SDL_GetPrefPath`, or `SDL_GetAndroidInternalStoragePath()` under `__ANDROID__`) is a Layer 4 item, with the system pickers (2d-1 final review, M3).
- The plan's File dialogs decision says type-ahead in the table is not provided; that line is stale: ItemView has type-ahead, and the file dialog's table uses it while it has focus (the guide's file dialog keys say so).

Rulings in force (2d-1):
- All of 2d is in `widgetbox::core`, except `wb::sdl3::FileSystem` and `App::fileSystem` (`widgetbox::sdl3`); the reserved `widgetbox::editor` target is retired (the "Where 2a-2 lives" row above). The optional code module stays `widgetbox::code` (2f).
- Escape inside a ColorButton's popup cancels the whole colour edit, uncommitted sub-field text included: the window closes the topmost dismissible popup before a focused field sees the key (`Popup::dismissByKey`).
- `isPathWithin` refuses more than the plan listed under Windows rules (NUL bytes, `\\?\`, `\\.\` and `\??\` prefixes, `CONIN$`, `CONOUT$`, `COM0`, `LPT0` and the superscript-digit device names, and any non-final segment that trims differently from its literal reading), and assumes case-insensitive directories (2d-1 Task 8).
- `widgetbox_editor_shell`'s smoke run swaps an in-memory `MemoryFileSystem` in for `App::fileSystem()`, so it never lists or writes the user's folders.

## From Layer 2d-2

Done (plan `docs/superpowers/plans/2026-10-25-layer2d2-property-grid.md`): the two rows the 2d-1 plan's disposition table left to 2d-2, "Property grid and inspector adapters; multi-object, arrays, nested objects, edit transactions" and "Dragging an asset onto an inspector field". The property model and its text forms (Task 1); `PropertyGrid` with categories, search, edit transactions, mixed values and the leaf editors (Task 2); the enum, flags, colour, vector and path editors, custom and replaced editors (`setEditor`) and drops onto fields (`meta.acceptDrop`) (Task 3); nested objects and arrays with add, remove, reorder and paging (Task 4); one undo entry per gesture through `setUndoStack`, `UndoStack::destroyed` and `historyRevision()`, and the two 2a-1 UndoStack residuals above (Task 5); `PropertyClass<T>` (Task 6). Task 7 replaced the editor shell's hand-made Transform form with a grid bound through `PropertyClass<SceneObject>` (Hierarchy in Multi selection, the shell's UndoStack, `app.fileSystem()` for Mesh, a host "curve" editor, a Project `ListView` that drags `"editor/asset"` text onto Mesh) and wrote `docs/guides/inspector.md`. Its smoke run drives the grid by queued input over a `MemoryFileSystem` (the rotation scrub as one "Edit Rotation" entry and Primary+Z, Name, the mixed Position X, Tags' + and a grip reorder, the Tint popup and Escape, Mesh's file dialog, an asset drop, the search, a collapsed category kept across selections); the 2d-1 file-dialog checks stay, and Escape mid-scrub, expressions, the ComboBox filter and the password and indeterminate widgets stay covered by their unit tests. No library API was missing.

- A multi-line string editor (2e's `TextEdit`): the hook is the editor registry, `setEditor("string", ...)` or a key of the host's (the inspector guide, section 5). → 2e → done in 2e-2 Task 7: the built-in editor key `"text"` (a wrapping TextEdit, 1 to 8 rows, committed on Primary+Enter or when focus leaves it, its own find bar and anchored popups not counting; the row actions in its context menu), shown as the editor shell's Description (2e-2 Task 9)
- Out of scope, recorded by the plan: virtualized property rows (rows are lazy and arrays paged), prefab-style overrides and per-property "modified" markers, undo for structural edits of arrays without `save`/`restore`, and copy and paste of whole objects or arrays.

## From Layer 2e-1

Done (plan `docs/superpowers/plans/2026-10-26-layer2e-text-edit.md`): `TextDocument`, a piece tree over an original and an append buffer with per-buffer line starts, normalisation (CR, CRLF, invalid UTF-8), the remembered line ending and UTF-16 helpers (Task 1); its undo history, shared by the views of one document, with Typing and Deleting runs, undo groups, a group limit and a byte limit, and the end-append rule (Task 2); `TextEdit`, a virtual `ScrollArea` laying out lines as chunks with their own caret stops, tabs laid out by the editor (`setTabWidth`), and `Role::TextEdit` (Task 3); editing, the clipboard, IME composition, read-only mode and `appendText`/`setLineLimit` for logs (Task 4); soft wrapping with the tailored UAX #14 subset, estimated rows refined in batches and scroll anchoring (Task 5); multiple cursors, column selection and Primary+D (Task 6); `text_search.hpp`, literal and whole-word search and a linear-time Pike-VM regex engine with step budgets (Task 7); the find and replace bar, searching in budgeted slices across frames (Task 8); counted performance tests for typing, scrolling and searching in 10k- and 100k-line files (Task 9). Task 10 made the editor shell's Console a read-only TextEdit and added a Notes panel (an editable one with the find bar, both driven by the smoke run through real input), put a TextEdit with its find bar open in the theme switcher, a read-only one in the mobile smoke app (`WB_SMOKE textedit-ready`, which the Android and iOS scripts and the desktop smoke now wait for), and wrote `docs/guides/text-edit.md`. No library API was missing.

- TextField merged typing after an IME commit into the commit's undo step (the issue the 2e-1 Task 4 review found in TextEdit, finding 3). → done in 2e-1 Task 10: the commit is an undo step of its own in TextField too, also when it arrives right after an empty composition (tests in `test_text_field.cpp`)
- `TextEdit::rectAt` does not yet honour a caret's row affinity at a wrapped row's break (a caret drawn at the end of the earlier row). → 2e-2, before `caretRect` and `openPopupAt` build on it (binding, 2e-1 Task 5 ruling) → done in 2e-2 Task 5 (`rectAt(p, trailing)`; `caretRect` and `openPopupAt` use the primary caret's affinity)
- Known costs, documented in the guide (section 5): an edit in a long line without spaces re-measures chunks in proportion to the edit's size (1-2 for a keystroke; about 230 for a 1000-byte paste into a 1 MB base64 line); an edit re-reads and hashes its line from the edit to the end (O(bytes)); opening a wrapped document reads every line length once; multi-change edits made by code or by another view sharing the document update this view's selections change by change. Open only if a host needs better.
- `ScrollArea::reveal` goes through `userScroll`, so a reveal drops the pending requests a scroll by input would (2e-1 Task 5, noted for the final review).
- A find state (`SearchState`) is reused after edits elsewhere when its line's length and hash still match (2e-1 Task 8). → rechecked in the 2e-1 final review: sound (a state depends only on the line's text); the final fix wave carries the hash across slices instead of re-hashing the line each slice, charges hashing to the step budget, and documents the rule in `text_search.hpp`
- Touch never selects in TextEdit (a pan scrolls, a tap places the caret), as in TextField: a read-only log on a phone cannot be selected or copied by touch. → done in Layer 4b (long-press selection with handles, for TextField and TextEdit together)
- 2e-1 final review fixes: a capped log (`setLineLimit`) cost O(lines) per `appendText` (every per-line table's gap moved to the front and back) → the gap buffers keep a dead head for front erases and the row map extends and trims its prefix sums in place (counted test: the same cost at 10k and 100k lines); `EditMerge::Join` lets an input plug-in's edit join the newest undo group without ending a typing run (2e-2 Task 6 uses it); `-Wshadow-uncaptured-local` in the Clang warnings catches the shadowing only NDK clang reported
- One GPU test in `build-asan-sdl3` failed once under `ctest -j16` load only and passes alone (2e-1 Task 8); watch for it.

Rulings in force (2e-1):
- C1: hosts push spans, decorations, markers and folds; `TextDocument::adjusting` moves them with the text before `changed`. No host code runs in layout or paint.
- C2: core's own linear-time regex engine (one line per match, ASCII case folding), never `std::regex`. S1: an empty match is never reported (the leftmost non-empty match, PCRE2's NOTEMPTY). S2: `findNext` stops at the step budget too, and both helpers take a budget. S3: whole word means neither edge of the match lies inside a word.
- C3/P1: an unrecorded edit made only of insertions at the document's end (`appendText`) keeps undo and redo; any other unrecorded edit (line-limit trimming, a host `setText`) clears the history.
- C4/P2: the tab width is a TextEdit property (`setTabWidth`, 1 to 16, default 4); kerning restarts at chunks of at most 2048 bytes, at tabs and at wrapped rows.
- C5: UAX #9 bidi and the table-driven parts of UAX #29 and UAX #14 are owned by the text module (`FontSystem`); TextEdit takes every x from `caretStops` and moves in logical order so it inherits them unchanged (the dispositions rows above; README known gaps).
- An IME commit is an undo step of its own; a document change that does not touch the composing caret's line keeps the composition (a console receiving output stays usable with CJK input methods).
- TextEdit consumes Space only plain or with Shift, and never Tab with Ctrl, Cmd or Alt (Primary+Tab is the way out of a Tab-inserting editor).
- A whole-line copy pastes above the caret's line, for one caret as for several; the find bar searches in slices of `kFindFrameSteps` (1 000 000) steps per update, visible lines first, `kFindDebounceSeconds` (0.15 s) after typing.
- All of 2e lives in `widgetbox::core`; only 2f's code module is a separate target (`widgetbox::code`).

Out of scope, recorded by the plan: the six extension hooks (styled ranges, decorations, gutters, folding, anchored pop-ups, input plug-ins), the property grid's multi-line string editor (the "From Layer 2d-2" item above) and their performance test (2e-2; → done in 2e-2, see "From Layer 2e-2"); full UAX #9, full UAX #14 and the table-driven parts of UAX #29 (the text module, above); Unicode case folding in search (core search: it needs tables), multi-line patterns and search in a selection; Apple-native text keys (Option+arrows, Cmd+arrows; for TextField and TextEdit together) (→ left open by the 2f-1 disposition: not a code-module item; core text follow-ups, before Layer 3's desktop polish, with a macOS check); overwrite mode, visible whitespace, a minimap, line move, duplicate and comment commands, snippets (2f plug-ins or host commands through 2e-2's hooks) (→ done in 2f-1: line commands in Task 6, snippets for completion items in Task 9; a user snippet library stays the host's); a monospace font (2f decides whether to embed one) (→ decided in 2f-1 by F4/P1: JetBrains Mono embedded in `widgetbox::code`, Task 2, and registered by `CodeEditor`, Task 7); undo across the host's `UndoStack`.

## From Layer 2e-2

Done (plan `docs/superpowers/plans/2026-10-26-layer2e2-text-edit-hooks.md`): styled ranges (span classes and prioritised layers, `TextSpan.<class>` rules and `setSpanStyle`, per-glyph colours through the new `Painter::glyphRun` overload, chunks split at font-family edges, `visibleLines`/`visibleLinesChanged`) (Task 1); decorations (Highlight, Underline, Squiggle, Box, Strike; `TextDecoration.<class>`; tooltips through `tooltipAt`, hidden when their data changes through the new protected `Widget::tooltipSpotsChanged`) (Task 2); gutters (line numbers, host marker columns, `GutterMarker.<class>`, `gutterPressed`) (Task 3); folding (regions, the folding column, the box after a folded line, Primary+Shift+`[`/`]`, `indentFoldRegions`) (Task 4); anchored pop-ups (`openPopupAt`, `caretRect`, `closePopups`, `Popup::moveNear`), hover (`hoverRested`/`hoverEnded`), `viewChanged` and the TextEdit's own context menu with `contextMenuOpening` (the new protected virtual `Widget::contextMenuFor` keeps it off the gutter and the find bar) (Task 5); input plug-ins (`TextEditPlugin`, `addPlugin`) and the edit API (`applyEdits`, `insertText`, `typeText`, events' later edits joined with `EditMerge::Join`) (Task 6); the property grid's `"text"` editor (Task 7); the 2f contract test over the public hooks only and counted typing budgets with every hook loaded on a 10 000-line file (Task 8). Task 9 put the hooks in the editor shell's Notes (line numbers, a bookmarks gutter with the host rule `GutterMarker.bookmark`, indentation folds and TODO marks refreshed 0.3 s after the last edit) and Description (`"text"`), driven by its smoke run through real input, put line numbers, markers, each diagnostic squiggle, a highlight, a box and a folded region in the theme switcher, and wrote sections 8 to 15 of `docs/guides/text-edit.md`. The contract found no missing hook. Also fixed on the way (Task 1 review): `GapVector::moveGap` self-move-assigned an element when the gap was empty, which emptied a `std::vector` element; main was not exposed (its GapVectors held trivially movable types and `unique_ptr`).

- The line being composed by an IME is painted without spans and has no decoration tooltips. → 2f follow-up (the code module decides whether the composing line keeps its highlighting) → kept as is (closed) by 2f-1: the preedit is drawn plain and underlined, as TextField draws it, and the highlighter colours the line again at the commit; changing it would be a core paint change no hook needs (`docs/guides/code.md`, section 12)
- A host cannot turn the TextEdit's own context menu off: `setContextMenu(nullptr)` reinstalls it at the next context click, key or layout (2e-2 Task 5 fix 7). → done in the 2e-2 final wave: `setEditMenu(false)` turns it off, and a host's or an ancestor's menu opens over the text again (as in 2e-1).
- `viewChanged` may fire more often than strictly needed (a wrap refinement that changes a row count, an edit below the view); it never misses a scroll, edit, fold, wrap, resize or font change (2e-2 Task 5, accepted). Hosts treat it as "check the placements".
- Every TextEdit in a window keeps a hidden Menu in the overlay, built after its first layout there (2e-2 Task 5, accepted).
- A gutter right click opens no menu (`gutterPressed` reports it with button 2), so a breakpoint menu is the host's; a gutter-aware `contextMenuOpening` is not provided (2e-2 Task 5 review, accepted).
- A touch tap on the line numbers emits `gutterPressed` without selecting (2e-1's "touch never selects"; done in Layer 4b: a hold on the line numbers selects the line, a hold on another gutter column emits `gutterPressed` with button 2). The `gutter` part's padding pads only the line-numbers column (2e-2 Task 3, accepted).
- Joining a fold region's start line onto the line above (Backspace at its column 0) drops the region; Enter then Backspace round-trips. Primary+Shift+`[` folds only the innermost region holding the caret, never an outer one when it is already folded. The folding column is one line height wide (2e-2 Task 4, accepted; in the guide).
- A consumed `pointerDown` still focuses the TextEdit (the window focuses on press before dispatch). `detached` is not called when the TextEdit is destroyed: plug-ins clean up on `TextEdit::destroyed` (2e-2 Task 6, documented).
- Span storage per line: a span layer keeps a `std::vector<TextSpan>` per line in a GapVector (a 24 B slot plus a separate heap block), measured at 104 B/line for 5 spans and 56 B/line for 1, more than the document and view together (68 B/line). Storing a layer's spans in one flat per-layer array with a per-line offset/count (or a small inline buffer per line) would cut it; the mapping touches only a change's first and last lines either way (2e-2 final review M6). → 2f follow-up (2f pushes a lexer layer on every line) → done in 2f-1 Task 1: one span pool per layer with 8-byte per-line slots, capacity classes and compaction (at most 90 B/line for 5 spans, 26 for 1), `TextEdit::spanMemoryBytes()`
- The `"text"` property editor: if focus moves from a popup anchored at it straight to another widget while the popup stays open, the commit waits until the popup closes, or until the grid flushes owed commits before another edit or a re-layout of its rows (2e-2 Task 7, accepted).

Rulings in force (2e-2):
- C1 holds: hosts push spans, decorations, markers and folds; `TextDocument::adjusting` moves them before `changed`; no host code runs in `measure`, `arrange`, `placeContent` or `paint`.
- P2: a span's font family is a chunk boundary (measured and shaped in that family, its hash includes the family); colour-only spans touch paint only.
- P4: the TextEdit's own menu is reached through the `contextMenuOpening(menu, caret)` signal, not a public `contextMenu()`; the menu opens only for the text (not the gutter; the find bar's goes to the parents).
- P5 and P6: tracked popups are re-placed with the non-raising `Popup::moveNear`; a popup's top is the row's bottom plus `popup.gap()`.
- P7: overlapping `applyEdits` ranges throw `std::invalid_argument` and change nothing.
- P8 and the 2e-1 amendment: the end of an event runs the plug-ins' `edited` hooks, then `selectionChanged` hooks and signal, then `edited`; every recorded edit of an event after its first records with `EditMerge::Join` (R1: `applyEdits(..., Join)` outside an event, or as an event's first edit, records as `Never`). After an edit of the event, `setSelections` keeps the typing run and updates the step's selections-after; without one it ends the run. A completion accept records with `EditMerge::Typing` at every caret.
- P11: a change that keeps the line count visits only its own lines' decorations, markers and fold regions (plus the few multi-line decorations starting before it); one that adds or removes lines visits every later one.
- P12: a highlighter re-lexes synchronously in `changed` from the change's first line until the lexer state matches, and lexes far jumps lazily within a per-update budget (the contract's toy).
- P13 as amended: the contract's toy lexer, highlighter and completion live in one shared `tests/core/text_code_toy.hpp` that includes public headers only.
- P14 as amended: the `"text"` editor commits on `focusWithinChanged(false)` and Primary+Enter; menus and popups anchored at it do not count as leaving; its menu carries the row actions ("Copy Value", "Paste Value", "Reset to Default", array items).
- P15: Primary+Z inside a focused TextEdit undoes its text; the editor shell's UndoStack is reached once focus is elsewhere (the shell's smoke clicks the Hierarchy first).
- P16: `TextDecoration.highlight` and `TextEdit::fold` use the built-in themes' local highlight colour (`alpha($primary, 20%)` in `widgets.wbtheme`); host classes such as `GutterMarker.bookmark` are host rules.
- P18: an insertion at a span's start moves it, one at its end does not grow it; a joined line's tail keeps its spans. Gutter markers: a join keeps the first line's marker, else the second's; Enter at a marked line's column 0 moves the marker down.
- P19: `addGutter` with an existing id, `"line-numbers"` or `"folding"` throws `std::invalid_argument`; marker calls on an unknown column do nothing.

Out of scope, recorded by the plan: inline widgets and hints drawn between characters (inlay hints, code lens: a later decoration kind, since segments would need gaps); a minimap; per-span font sizes and italics (no italic faces are embedded; weights by family only); sticky scroll; a breakpoint UI (markers and `gutterPressed` are its parts); split views inside one TextEdit (two TextEdits sharing a document do it).

## From Layer 2f-1

Done (plan `docs/superpowers/plans/2026-10-27-layer2f-code-module.md`): pooled span storage per layer, `TextEdit::spanMemoryBytes()` and `kMaxSpansPerLine` (Task 1); the optional `widgetbox::code` target over public headers only (the package component `code`), the `Lexer` interface with `LexState`, `LexContext` and lossy states, `LanguageConfig`, the syntax colours in the built-in themes, and JetBrains Mono embedded with its licence (Task 2); the Lua 5.4 and Python 3.12 lexers (Task 3); the C++26 and C# 12 lexers, with a whole-document oracle test for all four (Task 4); the incremental `Highlighter` with counted budgets (synchronous re-lex to a state match, a bounded speculative view pass, idle slices bounded in lines and bytes; `TextChange::remaining` and `TextEdit::spanGeneration()` added to core for it) (Task 5); `AutoIndentPlugin`, `PairingPlugin`, `LineCommandsPlugin` and the line-command functions (Task 6); the language-service interface (`Reply` with `onStale`, revisioned `DiagnosticSink::publish`), `CodeEditor`, diagnostics as squiggles and gutter markers, and `installCodeFont` with `FontSystem::hasFamily` (Task 7); completion (fuzzy word-start matching, merging, multi-caret accept; `TextEdit::runAsInputEvent` added to core for the double-click accept) (Task 8); snippets and tab-stop sessions (Task 9); hover cards, signature help, go-to-definition and formatting (Task 10). Task 11 added the counted budgets with the whole module loaded (`tests/code/test_code_editor_perf.cpp`), the editor shell's Script panel (a Lua `CodeEditor` with the host `EngineApiService`: completion with snippets, hover, signature help, definition and an unknown-member warning, driven by the smoke run through real input), the theme switcher's C++ sample, the mobile smoke app's highlighted TextEdit (`WB_SMOKE code-ready`, waited for by the desktop, Android and iOS smoke runs), the `nocode` CI job, and `docs/guides/code.md`.

- The budget test found `CodeEditor` setting every gutter marker again at the end of each edit call (1 500 marker sets per keystroke with 2 000 diagnostics). → done in 2f-1 Task 11: only the markers of the lines an edit call's changes left are set again (`CodeEditor::Stats::markersSet`, with `diagnosticsPushed`, P15)
- Python f-string field brackets saturating at 63 and `struct A::B final` (2f-1 Task 4 review, queued). → done in 2f-1 Task 11: a saturated field makes the state lossy (as C#'s holes), and `final` after a qualified class name is a keyword
- A hover card closes `kHoverSeconds + kHoverCloseSeconds` after the hover ends while the pointer stays over the text, because TextEdit reports no pointer positions between rests (2f-1 Task 10 review, queued): a core hook for pointer moves over the text, or a pointer-position query, would let it close as soon as the pointer leaves `HoverInfo::range`. → done in the 2f-1 final review wave: `TextEdit::pointerMoved` (core) reports the cluster under a hovering pointer as it changes; the card closes `kHoverCloseSeconds` after the pointer leaves the range (unless it reaches the card)
- A document replacement noticed during a change runs `CodeEditor`'s reopen (services closed and opened, `diagnosticsChanged`) inside `TextDocument::changed` (2f-1 Task 10 review, queued); posting it after the edit call, as the stale callbacks are, would let its handlers edit. → done in the 2f-1 final review wave, with the same for `setText` (final review finding 1: a throw inside `TextDocument::reset` hid the reset from later listeners, and on-stale callbacks there could not edit): inside the document's signals the editor only follows the new document; the services' close and open, the on-stale callbacks and `diagnosticsChanged` run after the edit call (posted, or the next call or handler first)
- 2f-1 final review, also done in its fix wave: the code headers are installed only with the `code` component (the `nocode` job's consumer-install check asserts it); `Location::columns` (`ColumnUnits::Utf8Bytes` or `Utf16`) for ranges a service could not convert, before 2f-2 depends on it; incremental fold refreshes (`CodeEditor::Stats::foldLinesScanned`); hover in the never-replies budget; `EngineApiService` in its own header; the 2f-2 plan amended to cancel every stale request, resync on a revision gap and map diagnostics versions to revisions.
- `TextDocument` emits `reset` and `changed` through one `Signal::emit`, so the first listener that throws hides the change from the later ones (2f-1 final review, optional hardening): `CodeEditor` no longer runs host code there, but a host lexer or handler still can. Emitting slot by slot and rethrowing the first exception at the end would close it for every listener. Open: a core plan.
- `WIDGETBOX_CODE=OFF` is built and tested in CI by the `nocode` job (with SDL3 and the examples, so the `WB_HAVE_CODE=0` paths compile), which also builds the module with `WIDGETBOX_TEXT=OFF` through the consumer-install check (P13, P14; a job of its own rather than a second build inside `default`).
- Known limits, documented in the guide (section 12): Python's `match` subject split across lines reads as an identifier; shown lines below an off-screen state change converge over idle updates; no hook reports a caret moved by code (a completion session sees it at the next key, layout, input or answer).

Rulings in force (2f-1):
- F1: `CodeEditor` is a helper the host owns (not a widget); it goes inert when its TextEdit is destroyed and creates its popups lazily in the window overlay. One per TextEdit.
- F4/P1: `widgetbox::code` embeds JetBrains Mono 2.304 (OFL) when text is built and links text then; the built-in themes give `TextEdit.code` and `Label.code-hover-code` that family; `CodeEditor` registers it; core does not grow for it.
- F5: the eleven syntax classes' rules live in core's built-in themes (and `$syntax-*` tokens in the example theme files).
- Lexers are single forward passes; states are compared with `lexStatesMatch` (a lossy state matches nothing); one `LexContext` per highlighted document, cleared on every start-over.
- The Highlighter re-lexes each touched line once per edit call (`TextChange::remaining`), synchronously to a state match or the view's end (inserted lines included; at most `kSyncLines` above the view), lexes far jumps speculatively and the rest in idle slices of `kIdleLines` lines and `kIdleBytes` bytes, and detects a replacement by document identity, revision and `spanGeneration()`.
- Services are asynchronous: the editor never waits, drops stale answers, caps items (`kMaxCompletionItems`), reads features and triggers at each decision (P10), and runs the stale callbacks and `diagnosticsChanged` caused by a document change after the edit call (posted). A publish carries its revision and is mapped forward through the last 256 changes.
- A completion accept is one `EditMerge::Typing` edit at every caret; typing in strings and comments does not auto-trigger; an answer asked at an older revision keeps no range and no additional edits (P11).
- A snippet session maps its own stops (P2), survives edits outside them, keeps at most 1024 stops, and treats transforms as plain mirrors.
- Pairing's wrapped closer is typed over and multi-character input is never paired (P12); keyword dedent fires once, on the character after the whole keyword (P21).
- Performance bounds are counted, never timed; the smoke runs poll frames rather than wait (P20).

Out of scope, recorded by the plan: the LSP client and everything over JSON-RPC (2f-2) (→ done in 2f-2, see "From Layer 2f-2"); semantic tokens, server folding ranges, code actions and quick fixes, rename, references, document symbols, inlay hints and code lens (the hooks exist: a higher-priority span layer, `setFoldRegions`; a later stage or the host); a user snippet library (a host service returns snippet items); per-language formatters (design "no built-in formatter"); highlighting inside hover code blocks beyond a single-language Label; Unicode identifier classes beyond "every byte from 0x80 is an identifier byte"; Apple-native text keys (core text follow-ups).
- Indent folds: the incremental fold refresh rescans the enclosing top-level block after each typing pause, so a file whose whole body is indented (a Python class, a C# block-scoped namespace) rescans most of the file each pause (a few ms at 10k lines; never per keystroke). Re-convergence or idle slicing would bound it (2f-1 final re-review). → open

## From Layer 2f-2

Done (plan `docs/superpowers/plans/2026-10-27-layer2f2-lsp-client.md`): `Json` with a strict, bounded, locale-independent `parseJson` and `dump` (`JsonLimits::maxDepth` clamped to `kMaxJsonDepth` 512, `maxValues` 2 000 000) (Task 1); core's `process.hpp` (`ProcessLauncher`, `ChildProcess`, non-blocking `IoResult`s), `wb::sdl3::ProcessLauncher` over `SDL_CreateProcessWithProperties` and `App::processLauncher()` (Task 2); the JSON-RPC connection over an `LspTransport` on one I/O thread per server, with bounded draining, flood coalescing and the outbox cap, `WIDGETBOX_CODE_LSP` and `WB_CODE_HAS_LSP`, `Threads::Threads` and `find_dependency(Threads)` (Task 3); `LspClient`'s lifecycle and failures, `stdioTransport`, `releaseThreadResources()`, and the SDL child registry (children outlive the App safely; `SDL_Init` and `SDL_Quit` under its lock) (Task 4); document sync in UTF-16 and UTF-8, `uri.hpp`, and diagnostics mapped by version to revision (Task 5); completion, hover, signature help, definition and formatting from the server, cancellation through `Reply::onStale`, and 2f-1's request rebuild after an editing `onStale` (Task 6); the `widgetbox_fake_lsp` executable and end-to-end runs through real child processes (crash, hang, ignored shutdown, a 100 000-message flood, UTF-8) (Task 7); the server presets, the editor shell's Script panel over LSP with Restart, and the Android build with the client off (Task 8); the guide's section 13, `embedding-sdl3.md` section 10, `mobile.md` section 11 and the README (Task 9). The opt-in real-server run: clangd reached Running and answered completion; the other presets were not installed on the development machine.

Rulings in force (2f-2):
- Threads: one I/O thread per client is the only caller of the transport after `start`; the UI thread owns every widget, document, `Reply`, signal, handler and reply callback; the threads meet only in the outbox (serialised frames), the inbox (parsed JSON) and configuration copied before the thread starts. Posted jobs hold a `weak_ptr` and the I/O thread never holds a strong reference to UI state. I/O counters are relaxed atomics; `stats()` is a snapshot.
- The drain budget: one posted drain job at a time, at most `kDrainMessagesPerUpdate` (64) messages per update, popped before they are handled (a throwing handler never stalls the drain); the I/O loop catches everything and fails the connection.
- The destructor's wait is bounded (Task 3 ruling, superseding the plan's "joins"): it closes the post gate, stops the loop and waits at most `RpcConfig::terminateWaitSeconds` (5 s; zero or less means no wait), then detaches the I/O thread, which co-owns the transport. So a transport can outlive the client, its Context, the launcher and the App, and every `LspTransport` and `ChildProcess` must stay valid then; `wb::App` closes live children's pipes before `SDL_Quit`. Thread teardown: the I/O thread calls `releaseThreadResources()` before it destroys the transport; hosts that run `wb::sdl3` children on their own threads call it, and wrappers forward it.
- Hostile servers: a framing error, an oversized message, the outbox past twice `maxMessageBytes`, an `initialize` timeout or error, an exit while not stopping, or an exception on the I/O thread fails the client; a malformed body is skipped and counted. Past `kMaxInboxMessages` (10 000) queued messages, or queued bodies of `maxInboxBytes` (twice `maxMessageBytes`), notifications and server requests are dropped and publishes for unopened uris too; publishes for a queued uri always coalesce; responses are never dropped. Diagnostics are cut at 10 000 per publish and completion items at `kMaxCompletionItems + 1` on the I/O thread; `additionalTextEdits` at 100 per item; definition locations at `kMaxLocations` (1 000); signature help at `kMaxSignatures` (100) signatures and `kMaxSignatureParameters` (256) parameters each on the I/O thread, its offsets converted in one sorted sweep and its string labels searched on from the previous one (final review I1); trigger characters at `kMaxTriggerCharacters` (64) per list. Once the client has failed or stopped, nothing from the server reaches the host (no signal, message, log or answer); pending `LanguageService` replies are answered empty so rounds end, and its diagnostics are cleared.
- Stale answers: every request registers `Reply::onStale` → `$/cancelRequest`; the client has no cancellation rule of its own. Answers reach a `Reply` only while Running and not stale; completion ranges and additional edits only at the request's revision; formatting for an older revision is dropped; publishes map their version to the revision of that flush and are dropped past `kMaxRevisionLag`. An error answer to completion or signature help delivers nothing while this client's answer is showing (and answers empty otherwise, so the round moves on).
- P8 is superseded (Task 5 round 1): a second `TextDocument` under an open uri is not refused. `handles()` stays true; the open waits (no sync, requests answered empty) and its sync starts when the bound document's last open closes.
- Sync: one `didChange` per update (0-delay timer, or before a request), a full-text change on a reset, a revision gap, or queued ranges past the document's size (at least `kMinFullTextBytes`, 4 KiB; at most `maxMessageBytes / 4`). The stopAfter deadline is read on the calling thread.
- Process signals: SDL ignores SIGPIPE process-wide at the first launch (documented); the host must not ignore SIGCHLD or reap our children; only the direct child is killed (a wrapper must `exec`; documented in `code.md`, Task 8 review finding 7).
- ctest filters on doctest prefixes have no space after the colon (`code:`, `sdl3:`, `code-sdl3:`): doctest_discover_tests drops it. Task 9 checked the live docs, tools, CI and CMake: none used the space form (only historical plan files do; left as they are).

Open (2f-2):
- 2f-1 has no "hint closed" signal, so the client only estimates signature help's `isRetrigger` and whether its own answer is "showing" (same document, same line): after Escape a request on the same line still counts as a retrigger, and an error answer may be withheld while nothing shows. A `CodeEditor` signal (or a `Reply` flag) for the hint and list closing would make both exact. → open (a 2f-1 follow-up)
- Running the whole `widgetbox_sdl3_tests` binary in one process under TSan trips on lock-order inversions inside libdbus (SDL_Init/SDL_Quit). ctest passes `tests/sanitizers/tsan.supp` to every SDL test, but symbolizing for the suppression starts TSan's symbolizer as a child of the test process, so `test_process.cpp`'s `waitpid(-1)` check (no child left) failed in the whole-binary backstop `widgetbox_sdl3_all` and with it the CI `tsan` job. → done in 2f-2 Task 9: that check is skipped under TSan. Still open: run directly without the suppressions file, the binary stops at the first libdbus report (use ctest, or pass `TSAN_OPTIONS=suppressions=tests/sanitizers/tsan.supp`).
- A server announcing sync 0 gets no `didOpen` or `didClose` (Decisions: "With sync 0 nothing is sent"), although LSP sends them whenever `openClose` is true. → open (send open and close per `openClose` regardless of the change kind)
- The fake server executable's `stop-reading` mode self-exits 60 s after it stops reading, not after its input ends (it cannot see the end portably); no case uses it through the executable. → accepted
- The SDL child registry serialises `SDL_DestroyProcess` with `SDL_Init` and `SDL_Quit` only through `wb::App`; a host that calls `SDL_Init` itself while a detached client thread finishes a child is not covered (Task 4 concern). → open, documented
- `DocumentSync`'s fallback match for a publish whose uri is written differently is O(open documents) by string comparison. → open (a map by path if it ever matters)
- Only the direct child is killed: a server wrapper that forks rather than `exec`s leaves the real server running after `shutdown`, a failure or the App's exit. Nothing enforces "a wrapper must `exec`". → open (kill the process group on POSIX, a Job Object on Windows)
- The editor shell's LSP smoke (`example_editor_shell_lsp_smoke`) never runs under TSan: the CI `tsan` job builds without examples. The client's threads are covered under TSan by `widgetbox_code_tests` and `widgetbox_code_sdl3_tests`. → accepted
- The Windows paths added in 2f-2 (`pathToUri`/`uriToPath` for drive letters and UNC and `uri.cpp`'s `_WIN32` `kBackslashSeparates`, the `_WIN32` branches in `src/sdl3/process.cpp` and the test children, `_CRT_SECURE_NO_WARNINGS` on the test-child targets) have never been compiled; the MSVC CI job is the first to compile them. → check on the first MSVC run
- Final review fixes: signature help capped and converted in linear time (I1), trigger lists capped (I1), the inbox bounded by bytes (M1), a throwing `stateChanged` slot re-posts the states still queued (M2), `\` is a separator only on Windows and in drive and UNC paths, so a POSIX name with `\` round-trips (M3), comment and README nits (M4). → done. M5 (test-hook atomics bumped per position in `lsp_sync.cpp`'s sweep) → parked.
- `src/sdl3/process.cpp` holds the only `std::mutex` outside the code module (the per-child mutex and the child registry, Task 2 F9 and Task 4 F3); deliberate, since the registry must serialise `SDL_DestroyProcess` with `SDL_Init` and `SDL_Quit`.

Out of scope, recorded by the plan: the named-pipe transport (Microsoft's Roslyn server; the interface is ready), automatic server restarts, multi-root workspaces, `didSave`/`willSave`, file watching (`workspace/didChangeWatchedFiles`), semantic tokens, code actions, rename, references, symbols, inlay hints, progress UI (`$/progress` is ignored), `completionItem/resolve`, range and on-type formatting, pull diagnostics (`textDocument/diagnostic`), and launching servers on mobile (design §3).
- Indent folds (2f-1, above) stay open: not changed by 2f-2.

## From Layer 3a

Done (plan `docs/superpowers/plans/2026-10-31-layer3a-animation.md`): `Affine2` and `RenderTransform`, the Painter's transform and opacity stacks drawn at the raster scale `base * rasterStep(maxScale)` through a non-magnifying residual (`maxScale` the true largest singular value, Task 1 review ruling), rotated anti-aliased rects, the `Effect::Shadow` `uv` contract and the recompiled `ui.frag`, the reused `PainterScratch`, and `widgetbox_alloc_tests` (Task 1); `Widget::setRenderTransform`, `setOpacity`, `windowTransform` and the mapping functions in a lazily allocated `WidgetVisual` (Task 2); input in the widget's own frame: hit-testing through transforms, routed, bubbled and captured positions mapped, `visibleAt`, popup, tooltip, context-menu, IME and Menu press-drag anchors mapped, the hover refresh after a transform change, dock drop markers in the area's frame (Task 3); easing, `Tween`, the `Animator` with handles, `ScopedAnimation`, newest-wins ownership, delayed starts, time scale, ticks and redraw on demand (Task 4); the `animate()` builder with steps, `with`, staggers, To forms that continue from earlier steps, `propertyTo`/`radiusTo`, host properties and animated style values (Task 5); triggers (appear, disappear exits with `Transition`, enter and leave), the toolkit's removals and hides made immediate, recycled rows that do not replay appear, theme restarts by name (Task 6); `@animation`, keyframes, easing names, the trigger properties and `transition-ease` in theme files, with counted bounds (Task 7); `ValueBar` and `Counter`, with `sleepTicking`/`wakeTicking` (Task 8); `widgetbox_hud_demo` (Task 9); `animation.md`, `theming.md` sections 2, 4, 6 and 8, the README and this section, and the asan-sdl3 `code:` flake fixed (Task 10). Final review fixes: an animation that displaces a running one inherits its underlying value (implicit end keys, `Revert` and exits return to it; offset-0 `fromCurrent` keys continue from the current value), so a pop-in closed and reopened quickly, or an exit over a half-finished appear, no longer leaves a widget stuck part way (C1); size-relative keys on a widget not laid out yet are evaluated again after the layout, before the first paint (I1); spatial focus moves and `scrollIntoView` use the drawn rects (I2); instances whose targets are not drawn request no redraws and wake the app only at their end, and a looping on-enter stops with revert when its state is left, after the leave (I3); toolkit re-shows of internal parts are immediate; each widget lists its instances, so teardown, theme restarts and `stopAll` are linear; the owner array no longer depends on `AnimProperty`'s order (its values are now explicit and stable); `RemoveMode` is renamed `Transition` (it governs shows and hides too) and `kMaxExitSeconds` is a `float`; rotated gradients, images and nine-slices get an anti-aliased fringe.

Rulings in force (3a):
- Crispness: the raster ladder is capped at 16 (bounded atlas and tessellation memory); above it the residual stretches by `s / 16`, the one documented deviation from the spec's goal 1, with rotated text from `FontSystem` (coverage glyphs only) resampled; `Effect::SdfText` runs stay sharp under rotation (preflight P4).
- A residual that is a pure translation is rounded to whole physical pixels (hit-testing uses the exact value); the identity residual takes the untransformed path; singularity is judged per pushed transform, not on the product (Task 3), in painting, hit-testing and `mapFromWindow` alike.
- Events are in the widget's own frame: every pointer, scroll and drag position a widget receives, `tooltipAt` and `contextMenuFor` points; window-facing rects and points are mapped by the caller (`mapToWindow`, `mapRectToWindow`). An open popup re-places at layout only; transforms between a `DockArea` and its stacks are not handled (Task 3 ruling).
- Newest wins: each (widget, property) has one driving instance; a later track of the same property in one animation writes only once started (Task 4 I1 ruling). The newer instance inherits the displaced one's underlying value for implicit end keys and reverts; keys at offset 0 start from the current value (final review C1 ruling).
- Redraw on demand covers only what is drawn: an instance whose targets are hidden, in no window or under an ancestor's singular transform requests no redraw (a target's own transform does not count: a pop-in from scale 0 redraws; round 2 N1) (it still advances; `timeUntilNextTimer` reports its end, nothing for an endless one). A repeating on-enter (repeat other than 0, finite counts included; round 2 N2) stops with revert when its state is left, unless a leave animation takes the property (final review I3 ruling). Input follows what is drawn for spatial focus moves and `scrollIntoView` too (I2 ruling).
- The builder: `then()` resets `delay` while `duration` and `ease` carry; a To form continues from the previous same-property step's end (Task 5 rulings).
- Exits always restore the values they changed, and are cut at `Animator::kMaxExitSeconds` (5 s of animation time). Every `remove()` and `setVisible(false)` the toolkit makes on its own widgets is `Transition::Immediate` (preflight P3); virtualized views re-show recycled rows with `setVisible(true, Transition::Immediate)` (no appear), while a TabView page switch plays appear (Task 6 ruling). Accepted edge rules (Task 6): a pending removal beats a later `setVisible(true)`; a theme restart keeps an animation the new style still names; no enter or leave on hidden or exiting widgets or for the initial state; an empty exit is a plain hide or removal; a throwing appear start drops that update's remaining appear starts.
- Errors that cannot propagate where they happen (the builder destructor's start, `ScopedAnimation`'s destructor, an exit's first values) are stored and rethrown from the next `Context::update()`.
- The carried "pimpl for every public class with state" ruling excludes `Widget` subclasses: `ValueBar` and `Counter` keep their state in members, as every existing public widget does (Task 8 ruling). `Animator` and `AnimationBuilder` are pimpl.
- Spec §8 disposition (Android, per-sub-plan performance): counted work and the allocation tests run on desktop only; the Android job proves the build (Decisions "Android"). The allocation tests are also skipped under TSan (Clang's TSan runtime defines `operator new` itself; Task 4).

Open (3a):
- Unverified before merge: the `ios`, `macos` (including the Metal compile of the new `ui.frag.msl`), `msvc` and `lavapipe` CI jobs run only after the user pushes. SPIRV-Cross now drops fragment input location 2 (`vPos`, no longer read) from the MSL and HLSL fragment shaders; it is the trailing vertex output, which Metal and D3D12 accept as a subset. Check on the first macos and msvc runs. → check on CI
- TSan: the `gpu:` tests crash inside the Vulkan validation layer's thread under TSan on the development machine (even `createBorrowing rejects a null device`); environmental and pre-existing. The CI `tsan` job excludes `gpu`. → accepted
- A handler that sets a render transform on an ancestor in the middle of a bubble: the next level of that dispatch gets a position mapped before the change (the chain's "transformed" flag is read before the bubble). Theoretical. → parked
- A 3-step same-property chain whose middle run was killed on its own (per-run kill with partial overlap) can let the first run write after the third has started; same-target runs normally end together. → parked
- Theme parsing: declarations that only overwrite an existing keyframe value are not budgeted (linear in the source, about 1 s per MB of such declarations, so about a minute at the 64 MB file limit); past the key budget the parse continues and re-runs the pre-check per declaration (bounded). → open (a separate work budget)
- An exit whose start throws (a host setter) leaves the values its earlier tracks already applied: the hidden widget may carry, say, opacity 0 into its next show (`Animator::start`'s documented "ends without a revert"). → open
- Toast and Dialog closings, and Popup and Menu closes, do not play exits (their hides are immediate); let them opt in. → follow-up
- A stagger's origin that is also one of its own targets (an extra target naming the parent) is listed twice in the parent's instance list, consistently added and removed (Task 4 re-review). Harmless. → parked
- `test_hud.cpp`'s exact check at 1.1 s became `Approx(40).epsilon(1e-5)` plus an exact check one frame later (Task 8 re-review N2): a sleep accumulated in double and cast to float can end one ulp short, so the bar may tick for one extra, invisible frame. → accepted
- `widgetbox_hud_demo`'s smoke check (Task 9 Minor 4) was weak (the lag bar never behind the fill holds when both have snapped): it now also requires the fill to have moved off 100, the icon to have turned and an animation to be running. → done (final fix wave)
- Hovering a widget resolves its hovered style, which allocates (strings in `Style`); the allocation test of looping enters compares against the same hovers without animations rather than against zero. → parked (Layer 1 style resolve)
- A transform at rest at a scale off the raster ladder (a HUD element left at 0.9x) is drawn minified by up to 16 % through bilinear sampling (final review recommendation). Rasterising at the exact scale while the transform is unchanged would keep it crisp at rest. → follow-up
- The examples other than the hello world are desktop-only (`widgetbox_hud_demo` too, like the theme switcher). → accepted
- The asan-sdl3 `code:` flake (`test_lsp_sync.cpp:852`, "an older version's publish lands on the same text after a line was inserted above", under load; and once the `widgetbox_code_all` backstop failing at 281 s, well under its 600 s timeout, while every case passed alone): not a wall-clock budget. The server answers the Enter's `didChange` with its own publish; when that arrived before the test set its wake hook, its drain job was already pending, so the test's older publish was coalesced into it and posted nothing, and the 10 s `waitUntil` for a wake could never succeed. A 100 ms sleep before the hook reproduced it every run. → done in Task 10: the test waits until the client has read the server's publish (`stats().received`), sends the older one and waits until it was coalesced over it. 600 runs at 24-way load passed. The backstop failure left no log; it is most likely the same race.

Follow-ups, recorded by the plan: SDF (or MSDF) glyphs in `FontSystem`, so rotated text stays sharp; raster scales above 16x; exact rotated clipping and group opacity (3c's layers); Toast, Dialog, Popup and Menu exits; a timeline editor over the `Animation` data.

## From Layer 3b

Done (plan `docs/superpowers/plans/2026-11-01-layer3b-vulkan-renderer.md`): the shared planner (`include/widgetbox/detail/render_plan.hpp`, `src/core/render_plan.cpp`) and the shared shaders in `src/shaders/` with the `LinearScaled` output mode and the SDR white scale (Task 1); the `wb::vulkan` module (`widgetbox::vulkan`, `WIDGETBOX_BACKEND_VULKAN`, the `vulkan` package component), the Vulkan-Headers resolution and pin, loader dispatch through the host's `vkGetInstanceProcAddr`, `Device` and the validated GPU harness (Task 2); frame snapshots and the sequenced, collapsing texture-op queue for render-thread hosts (`FrameExchange`; pixel copies outside the lock) (Task 3); `Renderer` with declared targets, staged textures and the `prepare`/`draw` frame (Task 4); pixel parity with the SDL3 renderer within 1, colour encodings, the HDR scale and crispness at four scales (Task 5); render to image and external images (Task 6); `Presenter` for standalone apps (Task 7); device-loss recovery (`releaseDevice`, `recreate`, `recreateDevice`) and surface loss (Task 8); the Android Vulkan smoke app and `Presenter::Status::SurfaceLost` (Task 9). Task 10 added `widgetbox_vulkan_embedded` (a host swapchain, `VkRenderPass` and command buffers, an external scene image and a render-to-image "terminal" window; smoke `example_vulkan_embedded_smoke`), `docs/guides/vulkan.md`, the README section and the pointers in `embedding-sdl3.md` and `mobile.md`. Two library gaps found on the way, each fixed with its test: `Device` enabled `VK_KHR_swapchain` without `VK_KHR_surface` on the instance (a validation error for an offscreen host; found by the example's smoke), and the Presenter's surface-format query mapped `VK_ERROR_SURFACE_LOST_KHR` to `Failed` instead of `SurfaceLost`.

Rulings in force (3b):
- One SPIR-V and one planner for both renderers: `src/shaders/compiled/ui.{vert,frag}.spv` runs unchanged in `wb::vulkan` (a pipeline layout mirroring SDL_GPU's Vulkan layout, a flipped viewport), and `planDraws` is plain data in core.
- The slot promise (final-review fix): before the host records with slot `s` after recording with another slot, records with `s` for a newer frame number, or calls `prepare` with `s`, the GPU work it recorded with `s` has completed, and command buffers go to one queue in recording order. Each of those begins a new use of the slot (its rings rewound, its releases done), so redrawing the last Frame (prepare, then draw: the idle path) keeps memory flat; drawing the same or an older frame with the slot just used continues that use. Releases retire with the slot whose `prepare` applied them; cross-slot release relies on in-order completion on that queue (Task 6 ruling).
- Skip-prepare semantics (S11): skipping `prepare` on a frame is supported (`draw` uses the last prepared textures); never calling it is not. The op queue is bounded by collapsing superseded full updates, and its pixel bytes are `Stats::queuedOpBytes`.
- Linear blending on `_SRGB` and float targets: translucent pixels differ from the `backend.hpp` sRGB-encoded result (as the SDL3 renderer documents); opaque pixels match. HDR10/PQ only through the host's own tonemap from a float target.
- `Renderer::recreate`'s `info.targets` lists every live host target in id order, `addTarget` ones included; Presenter-owned targets are left out and re-declared by `Presenter::recreate`; a missing or mismatched target is refused (Task 8 ruling). `Stats::imagesLive` excludes the fallback white (Task 8 ruling).
- API (user ruling, final review): `DeviceCreateInfo::preferredDeviceName` is a preference (no usable device of that name: the usual pick), and `Presenter::target()` returns `std::optional<TargetId>` (nullopt while there is no swapchain).
- A failed Presenter submit hands the slot's applied texture work back to the renderer, which records it again with a later frame (Task 7/8 fix).
- On Android under SDL3, a present racing `surfaceDestroyed` may return `Presenter::Status::SurfaceLost`; that is expected, and the host keeps following the lifecycle steps (Task 9 ruling).
- The GPU harness keeps one wb::vulkan `Device` alive at a time; parity prefers a device off the NVIDIA proprietary driver (Task 5 ruling, below).
- Spec §8 disposition (Android, per-sub-plan performance): counted work (pipelines, buffers grown, draw calls, fence waits) and the allocation tests run on desktop, on an unvalidated device, counting only around WidgetBox calls (B3); the Android job runs the Vulkan smoke app on the test emulator (first frame with a pixel probe, background and resume with no texture re-created, rotation with no recreation storm).

Open (3b):
- Unverified before merge: the `ios` (the `widgetbox_vulkan` iOS compile), `macos` (the Metal compile of the regenerated `ui.frag.msl`), `msvc` and `lavapipe` CI jobs run only after the user pushes. No lavapipe on the development machine: every lavapipe-forced step was reported as not run (S6 ruling). → open (first push)
- **Layer 1 SDL3 `gpu:` cases that assumed the offscreen driver cannot claim windows (closed in the 3b final fixes).** SDL's offscreen video driver can claim a window for a GPU device when the Vulkan driver has `VK_EXT_headless_surface` (RADV, lavapipe; the NVIDIA proprietary driver has none). So on those drivers `test_gpu_owning.cpp`'s two failed-claim cases claimed successfully, and the failed-state case of `test_gpu_lifecycle.cpp` re-claimed its window instead of failing `recreateDevice`. `test_gpu_lifecycle.cpp`'s `device() != before` also failed there: a new `SDL_GPUDevice` may reuse the freed one's address. These made the GitHub `linux-lavapipe` job red on `main`. The fix is in the tests only: a second owning renderer claims the window first (SDL refuses a second claim of a claimed window, and drivers without headless surfaces refuse every claim), the failed-state case calls `injectRecreateFailure()`, and the handle-identity check is gone (the texture counts prove the re-creation). Verified with the default ICDs and with RADV forced.
- MoltenVK at runtime is unverified: `widgetbox_vulkan` compiles for iOS and `Device` enables portability, but no host has run it on MoltenVK. A manual check per release. → open
- Real (non-injected) device loss is untestable locally; injected loss idles the device first, so the validation layer's behaviour after a real loss is unverified (Task 8 ruling). → open
- Multi-window standalone: one `Presenter` per `Renderer` (a second create fails, since each Presenter waits only its own fences). Several Presenters per Renderer need a shared slot schedule. → follow-up
- HDR10/PQ targets drawn directly, and an HDR mode for the SDL3 renderer. → follow-up
- Review minors deferred during execution (the full list is in the local SDD progress log for the final review), among them: a failed draw is still presented and counted; a double submit failure destroys an acquire semaphore that may have a pending signal; `recreateDevice` reads the child count outside the registry mutex; a failed upload of an Update is dropped silently with `prepare` returning true. → open (final review)
- **NVIDIA multi-device image corruption (driver, outside WidgetBox).** On the NVIDIA proprietary driver 615.78.08 (open kernel module, GeForce RTX 5070 Laptop GPU), rendered images occasionally read back row-block scrambled or cleared when two or more VkDevices are alive in one process. It happens even when only one of them renders, and whether the renderer is wb::vulkan or SDL_GPU's. It never happened with a single device in the Task 5 soaks; the Task 10 soak below saw it with one. RADV (Radeon 890M) is clean with two devices. Found by the 3b Task 5 parity cases, which need SDL's VkDevice beside wb::vulkan's.
  - Reproduction: two `VkDevice`s on the NVIDIA GPU in one process (each from its own `VkInstance`); render a 128 x 128 scene on one, read it back, compare with the first render. Soak counts (one row per run of the parity file, or per render):

    | condition | failed |
    |---|---|
    | parity file, SDL and wb::vulkan on NVIDIA, NVIDIA ICD only | 5 of 200 runs |
    | parity file, both ICDs, both renderers on NVIDIA | 16 of 200 runs |
    | parity file, both renderers on RADV (NVIDIA device idle) | 0 of 200 runs |
    | parity file, RADV ICD only | 0 of 200 runs |
    | parity file, NVIDIA started from runtime-suspended each run | 0 of 30 runs |
    | one wb::vulkan device on NVIDIA | 0 of 10 000 renders |
    | two wb::vulkan devices on NVIDIA, no SDL | 7 of 20 000 renders |
    | two SDL_GPU devices on NVIDIA, SDL3 renderer only | 15 of 20 000 renders |
    | one SDL_GPU device rendering, an idle wb::vulkan device alive | 8 of 10 000 renders |

  - Evidence: `.superpowers/sdd/2026-11-01-layer3b-vulkan-renderer/task-5-evidence/` in the local SDD workspace, not in git (side-by-side PNGs, dump texts, soak counts) and the Task 5 report's fix rounds. Every failure began with the dGPU active, so runtime power management is not the trigger.
  - Task 10 soak: the vkgpu case "renderToImage without dynamic rendering uses the renderer's own render pass", with only the shared device alive, failed 7 of 200 runs (one process per run, default ICDs) and 1 of 200 with the NVIDIA ICD only; 0 of 200 with RADV forced; at a later quiet time 0 of 200 again. Each failure was the same signature: the red rect read back 16 rows low (one 4 KiB page of the 64 x 64 RGBA image), or the image read back as zeros. Reading the same image back a second time gave the correct pixels, and so did a fresh render, so the image held the right pixels and the first copy-to-buffer read back wrong. A loop with no WidgetBox drawing at all (a buffer-to-image copy of a fixed pattern, then the harness readback, on one wb::vulkan `Device`) failed 23 of 2000, 70 of 3000 and 55 of 1500 times on NVIDIA in busy periods (other Vulkan processes, another project's tests and editor, ran on the GPU then) and 0 of 3000 in quiet ones, with the same 16-row and all-zero signatures; with a HOST_CACHED readback buffer 85 of 3000; without the validation layer 54 of 3000; RADV 0 of 3000. Validation, synchronisation validation included, reported nothing. So the defect also appears with one VkDevice in the process, its rate following the GPU's load from other processes, and it is not in WidgetBox's code. The test was not changed beyond dumping images on failure (`vt::dumpFailure`); no retry was added.
  - Ruling (3b Task 5): treated as a driver defect. The parity cases run on a device that is not the NVIDIA proprietary driver (`VkPhysicalDeviceDriverProperties::driverID`, else vendorID 0x10DE), and are skipped with a message when only NVIDIA exists (`WB_PARITY_ALLOW_NVIDIA=1` forces them). Outside parity, the vkgpu harness keeps one wb::vulkan Device alive at a time (`AllocationDevice` releases the shared device while it lives).
  - A bug report to NVIDIA is for the user to file. Draft:
    > Title: Rendered images corrupted when two VkDevices are alive in one process (615.78.08, RTX 5070 Laptop)
    > With two VkDevices (separate VkInstances) on the same NVIDIA GPU in one process, about 1 in 1500 renders of a 128x128 R8G8B8A8 target reads back with rows displaced in blocks, or as the clear colour, after a fence-waited submit and a correct copy-to-buffer barrier.
    > It happens even when only one device submits work. With a single device it was 0 of 10 000 in one soak, but a later soak saw the same corruption with one device (a buffer-to-image copy then an image-to-buffer readback, 1 to 3 % while other processes used the GPU); RADV in the same process is unaffected.
    > Validation (1.4.363) reports nothing. Reproduction: create device A and B, render and read back on A in a loop, compare with the first result.
    > Linux 7.2, open kernel module 615.78.08, hybrid laptop (runtime D3 fine-grained enabled); a minimal repro program can be provided.
  → open (user to report; re-test parity on NVIDIA with `WB_PARITY_ALLOW_NVIDIA=1` on each new driver)

## From Layer 3c

Done (plan `docs/superpowers/plans/2026-11-03-layer3c-layers-effects.md`): effect types, sanitising and lerp (`effects.hpp`) and the widget, style and theme API (Task 1, Task 9); layers in draw data and the Painter (Task 2); the shared GPU-free planner `wb::detail::planEffects` (Task 3); `layer.frag` and `blur.frag` (Task 4); effects on the SDL3 renderer (Task 5) and on `wb::vulkan` (Task 6); parity and crispness (Task 7); custom shaders (Task 8); effect properties and keyframes in theme files and animations (Task 9); the guide (`docs/guides/effects.md`), the `widgetbox_effects_gallery` example and the Android glow probes (Task 10).

Rulings in force (3c):
- Layer and scratch textures are `R16G16B16A16_SFLOAT` (premultiplied, sRGB-encoded) on both renderers, not RGBA8 (R19): 8-bit layers round stacked translucent content twice. Cost: 8 bytes per layer pixel.
- Every backdrop capture starts transparent on both renderers, then the scene image, then the replayed WidgetBox content (R21, R11).
- Layer-vs-plain identity is within 1 where translucent draws do not overlap, and within 2 where they do (R22): the plain drawing rounds each blend to 8 bits, a layer rounds once. Cross-renderer parity stays within 1.
- An animated effect value replaces its field (absolute, like Background and Radius tracks); a held value outlives its slot, applies across colour kinds, and comes back when the slot is set again (R23).
- Theme `shader:` names resolve when the theme is parsed: a shader registered after a ThemeFile parsed needs a reload (R25: an unknown name and a slot set twice are Warnings).
- `CustomUniforms::rect` is the widget's unclipped frame (`LayerFx::frame`) and `layerRect` the clipped layer texture's rect; `state == 0` in ABI 1; the first pad word is the output mode (R13). Deform, Dissolve and Shine are laid out over the same frame (final review I1), so clipping never moves them.
- Layers containing a backdrop, or sampling an external texture, are never cache hits (R8, R18); spread results are cached with their layer (R12).

Open (3c):
- Custom vertex shaders: ABI 1 has only the fragment stage (ui.vert draws the composite); the version leaves room. → follow-up
- Effects on individual skin parts (a `CustomShader` on a skin): arrives with skins. → done in 3d (a part's `Style::effects` draws through `detail::PartEffects`; `effects.md` section 2, "Effects on parts")
- Metal at runtime on iOS is still a manual check per release (`mobile.md` section 10); CI only compiles the `.msl` (`metal -c` in the macos job). → open
- DXIL (the built-in `layer.frag`/`blur.frag` and custom shaders on D3D12) is verified only by compilation: no Windows GPU run. → open
- A layer with both a custom shader and a spread still runs the spread passes the custom composite ignores (planEffects cannot know which ids are registered). Wasted work only; documented in effects.md. → follow-up
- Review minors deferred during execution (the full list is in the local SDD progress log for the final review), among them: `nextShaderId` wraps to 0 after 2^32 registrations; a dissolve seed is parsed through a float (above 2^24 rounds); `Widget::effects()` returns a reference to shared scratch, invalidated by the next call; Vulkan reserves `composites * (1 + captures)` descriptor sets per window per slot (an upper bound); `Context` time is a float in `LayerFx` (precision in long sessions); the SDL3 owning mode plans effects three times per frame (CPU only). → final review
- One texture generation for the whole renderer (final review I3, ruling R26): every texture op a frame applies (a creation, an update, a destroy, an external bind) bumps it, and every cached layer compares it, so any one op re-renders every cached layer that frame. In an editor this is most frames: a viewport that rebinds its external image every frame (`setExternal`/`setExternalTexture` bumps the generation), or typing that uploads new glyph-atlas pages, renders the content of every cached glow, shine or isolated panel again, though none of them samples the texture that changed. Correct, but the R12 cache stops saving anything there. Proposal: a generation per `TextureId` (bumped by that id's ops only), and per cached layer the ids its content samples with the generations it was rendered at (collected while planning its draws; a small inline list, since a layer samples few textures), compared in place of the global generation; `planEffects`' `LayerCacheState` grows that list or a hash of it. External ids stay never-cached (R18). Documented in effects.md section 10. → done in 3d (per-texture generations: `detail::TextureGenerations` and `layerTextureKeys`; `effects.md` section 8)
- The Vulkan renderer has no log path: a custom shader whose pipeline cannot be built for a later target is reported by `RendererState::warn` to stderr, which Android does not show (logcat). Proposal: a message callback in `wb::vulkan::RendererCreateInfo` (like `DeviceCreateInfo::onMessage`), defaulting to stderr; as an interim option, `__android_log_print` under `__ANDROID__` (linking `log`). → follow-up
- The SDL3 Android glow probe (`tests/mobile/smoke_app.cpp`) draws the app's window again offscreen with a borrowing renderer on the App's device: it does not cover the owning renderer's effect paths or the presented image. → follow-up
- The pre-existing (3b) vkgpu case "renderToImage without dynamic rendering uses the renderer's own render pass" still fails intermittently on NVIDIA Release builds (see the 3b NVIDIA multi-device entry). → open

## From Layer 3d

Done (plan `docs/superpowers/plans/2026-11-16-layer3d-skinning.md`): skin types, style fields, sanitising and the cross-fade lerp (`skin.hpp`; Task 1); texture filters, density and the half-texel inset rule in the Painter and the draw data (Task 2); texture names resolved through a host callback (`Context::setTextureResolver`; Task 3); code skins (`Widget::setSkin`), the paint helpers (`src/core/skin_paint.*`) and focus-ring skins (Task 4); animated sprite-sheet skins on the frame clock, and the animatable `SkinTint` and `SkinFrame` (Task 5); image parts and marks for the game-facing widgets, with the new `track` part (Task 6) and for the editor widgets, with the catalogue's completeness check (Task 7); skins in theme files: `image()`, `image-set()`, `texture()`, `frames()`, densities, SVG at the largest window scale and its reload (Task 8); nearest sampling and per-texture layer-cache generations on both renderers (Task 9); GPU crispness, external skins and renderer parity (Task 10); the skinning guide (`docs/guides/skinning.md`), the `widgetbox_skin_gallery` example and the Android skin-mark probes (Task 11). The 3c entries "Effects on individual skin parts" and "One texture generation for the whole renderer" are done.

Rulings in force (3d):
- In theme files the region, the slices and the frames gap of an `image()`, `image-set()` or SVG skin are in 1x image units, multiplied by the image's total density (raster density times the written `Nx`), exactly as slices are, so one theme draws the same art at every scale; a `texture()` (resolver-named) region and gap are in the resolved texture's pixels, relative to the resolved region (Task 8 ruling).
- With no resolver set, `update()` leaves pending names unbound silently; a ThemeFile parse with no resolver gives the Warning `unknown texture '<name>'` per `texture()` and keeps the skin, which draws once a resolver is set (Task 3 and Task 8).
- A ThemeFile with a host `imageLoader` does not rasterise SVGs at the window scale (density 1). A scale-change reload re-reads the files inside `update()` and keeps the previous theme if decoding fails at a large scale (Task 8).
- Per-texture generations: destroying a texture forgets its id (generation 0, from one sequence, so no ABA) instead of bumping it; externals are uncacheable (R18 kept); no context-wide counter keys any cache (Task 9 ruling). The Painter's layer content hash includes `DrawCmd::filter` (Task 9 ruling).
- Vulkan `Stats::samplersCreated` is cumulative across `recreate` (2 per device creation).
- A skin to no-skin transition with a transparent background holds the old skin, then drops it at the end (the cross-fade draws the old look at full opacity; no fade-out over nothing). Documented as the translucency caveat in `skinning.md`.
- A focus-ring skin is drawn untinted (white) and ignores `focusRing.color`.
- A Splitter handle's mark needs `border-width > 0` (it is drawn over the centre line's rect).
- A `ColorPicker::preview` background paints over the checker pattern.
- Repeated boxes of one part (scrollbar axes, tabs, splitter handles, TextEdit rects, table header sections) share one layer key: with part effects only the first box is cached.
- `setSkin` re-resolves in the widget's last resolved state and retargets a running transition rather than snapping (Task 4 fix).
- `Theme::resolve` keeps a `thread_local` scratch and a stable insertion sort, so a hover toggle allocates nothing (Task 5 ruling; cost if wrong: O(n^2) on huge rule sets).
- The Vulkan skin-screen allocation case lives in `tests/vulkan/gpu/test_vk_effects.cpp` (the allocation executable has no Vulkan; the 3c precedent), sharing `tests/alloc/skin_screen.hpp` (Task 9 ruling).

Open (3d):
- Not in 3d (Decisions "Staging and scope"), each a follow-up:
  - flipbooks made of separate files, packed by ThemeFile (a sprite sheet covers them); → follow-up
  - tiled nine-slice edges; → follow-up
  - mipmaps (the `image-set` and SVG-at-scale rules cover minification); → follow-up
  - a ThemeFile atlas of all theme images (it would reduce texture switches); → follow-up
  - a separate radio mark for `MenuItem::check`; → follow-up
  - ~~packaging theme assets into the APK or bundle;~~ → closed in 3g (`wb_add_app ASSETS`)
  - custom vertex shaders (the 3c follow-up above). → follow-up
- One layer key per part: repeated boxes of one part with part effects render every box after the first each frame (correct, more passes). Proposal: key each box by its index within the part. → follow-up
- The budget's "exactly one redraw per flipbook frame change" is asserted per widget (Task 5 cases) but not on the whole reference skin screen. → follow-up
- A fade-out transient (`skinFrom` set, `skin` empty) fills an item view's drop indicator and hides a colour picker's checker for the transition's length (`item_view.cpp`, `color_picker.cpp`). → follow-up
- Review minors deferred during execution (the full list is in the local SDD progress log for the final review), among them: `tests/core/test_skin_parts.cpp` is about 1280 lines (split it); `describe(exception_ptr)` is duplicated in `theme_parse.cpp` and `theme_file.cpp`; a `frames()` fps out of range gets no diagnostic (it is clamped); the gap scaling in `theme_parse.cpp` keys "is an image" on `name == Invalid`; an external rebind erases and reinserts its generation node (a host call); `setExternal`'s parameter `external` shares a member function's name; the parity scenes hand-copy the paint helpers' semantics; the shared parity pair creates textures 1 to 4 that the skin screen's ids then overwrite through the tee. → final review
- The SDL3 Android skin probe, like the glow probe, draws the window again offscreen with a borrowing renderer (given the two probe textures under their ids): it does not cover the owning renderer's skin paths or the presented image. → follow-up
- Metal at runtime (skins on iOS) is still the manual per-release check (`mobile.md` section 10). The MSVC, mingw, macOS and iOS CI jobs run only after the stage merge is pushed. → open (first push)

## From Layer 3e

Done (plan `docs/superpowers/plans/2026-11-26-layer3e-game-input.md`; guide `docs/guides/game-input.md`): gamepad axes, devices and types in the events and the SDL3 platform (Task 1); input families (Task 2); stick and trigger synthesis and D-pad repeat (Task 3); focus neighbours, groups, wrap and memory with `enterFocus()` (Task 4); gamepad bindings and shoulder tab switching (Task 5); `ScreenStack` (Task 6); scaling presets, minimum targets and the safe rect (Task 7); `ButtonPrompt`, prompt icons and `@prompts` (Task 8); `VirtualStick`, `TouchButton` and `TouchControls` (Task 9); the allocation budget, crispness and parity tests and the `game_menu` example (Task 10); the Android and desktop smoke probes (`input-family`, `touch-stick`, `prompt`), the guides and full local verification (Task 11).

Rulings in force (3e; there was no R7):
- R1: no `sizeof` static_assert for the focus storage; a fresh widget has no `FocusNav` (checked through a TestAccess hook); size growth is judged by review.
- R2: events queued while routing are routed in the same `update()` (up to 8 passes), which changes when handler-queued events arrive.
- R3: the smoke app's family names (`keyboard-mouse`, `touch`, `xbox`, `playstation`, `nintendo`, `gamepad`) are local to it; there is no public `toString`.
- R4: spatial entry into a remembering group with no eligible memory keeps the spatial winner; memory redirects only when an eligible remembered widget exists.
- R5: screens are tracked through `childDetached`, not `destroyed` connections.
- R6: an unknown `@prompts` family or control is an Error (the theme does not load); parsing continues so later diagnostics are reported.
- R8: window or Context teardown releases held touch controls silently; removal inside a live window releases them.
- R9: focus moves driven by a held D-pad or stick repeat allocate nothing; focus memory is an intrusive list cleared by `~Widget`, replacing the plan's watch through `destroyed`.
- R10: a `ScreenStack` that holds focus only so back reaches it draws no focus ring (the built-in themes give it a zero-width ring).

Open (3e):
- Not in 3e (Decisions "Staging and scope"), each a follow-up:
  - right-stick scrolling; → follow-up
  - per-preset rules inside theme files; → follow-up
  - gestures and long press; → gestures done in Layer 4a (the [gestures guide](../../guides/gestures.md)); long-press menus and selection → done in Layer 4b
  - a second focus cursor; → non-goal
  - world-UI focus entry and HUD anchoring helpers beyond `Window::safeRect()`. → Layer 3f
- `lastMouse_` is one Context-wide reference point, so cross-window mouse moves add a spurious jump to the 8-unit travel outside `KeyboardMouse`. → follow-up
- `menu_bar.cpp` acts on a repeated A or DPadDown (reopen). → follow-up
- A pad entry created for a never-connected id (including the virtual id) lives until a removal; repeats for a destroyed window go to the first window. → follow-up
- A neighbour that is an ancestor of the focused widget acts as a silent block; nested remembering groups ("outermost with memory wins") are untested and unspecified. → follow-up
- `ScreenStack` Fade and Slide reset the screens' transform and opacity (undocumented in the header); the Theme-transition ghost path and pointer capture inside an exiting screen are untested. → follow-up
- Review minors deferred during execution (the full list is in the local SDD progress log for the final review). The MSVC, MinGW, macOS and iOS CI jobs run only after the stage merge is pushed. → open (first push)

## From Layer 3f

Done (plan `docs/superpowers/plans/2026-11-27-layer3f-hud-world-ui.md`; guide `docs/guides/hud.md`): `Vec3`, `Painter::imagePolygon` with its clipped fan and the shared `Fnv`, `Canvas::setSafeArea` and `detail::measureCalls` (Task 1); `WorldAnchorLayer` and its projection callback (Task 2); edge indicators and their built-in rule (Task 3); `TransientLayer` (Task 4); `Minimap` and its markers (Task 5); `Compass` (Task 6); `WorldScreen`, `Window::contentHash()` and `Context::redirectInput` (Task 7); renderer parity, crispness and world-screen tests on both renderers (Task 8); the reference HUD budget, the bench and the mobile probes (Task 9); the World tab of `hud_demo`, the theme mirror and the guide (Task 10).

Rulings in force (3f):
- The arrow of `WorldAnchorLayer` is a fixed 12-unit triangle; there is no min-size style property (a shared theme change outside 3f), and a part skin replaces it. The guide does not claim a min-size rule.
- The plan's theme tokens `$foreground` and `$muted` are `$text` and `$text-muted`.
- A Circle minimap paints its background and border round itself (the style radius is ignored); a Rect one paints the ordinary box with the style radius (built-in `$radius-md`). The shape never touches the tag.
- A compass major tick under a drawn label is capped at `min(0.7 h, h - label height)`: the spec's 70 % ticks, an 11-point label and a 28-unit height conflict.
- The reference-HUD allocation case warms up a full 360-frame orbit plus 30 frames: the 316 first-shape allocations of the first 30 frames are bounded text-cache growth, which the constraints count as growth.
- The desktop smoke prints `WB_SMOKE minimap ok (headless, drawn)`; Android requires the pixel form.
- `hud_demo`'s terminal is a host-drawn plate texture, not the screen's own window: `App::renderer()` exists but the owning renderer ignores `setTarget` and there is no render-to-texture hook, so the demo forwards clicks as uv but does not render the screen's window into a texture (`examples/embedded`, `examples/vulkan_embedded` and the GPU tests show that path).
- Commit trailers say Claude Opus 5.5 (the user's rule overrides the harness).

Spec §8 disposition (reference HUD, 1 ms CPU budget): counted work and the allocation tests run on desktop; `widgetbox_hud_bench` reports time and never asserts it. Local, default job: mean 75.4 us over 600 frames (p99 93.9, max 121.7). CI (run 46082702308, Linux default job): mean 87.8 us over 600 frames (p99 103.5, max 117.1). The allocation tests are skipped under TSan, as in 3b and 3c.

Open (3f):
- Text input and IME for world screens: the input redirect carries keys and gamepad events, but the platform's text input (IME, soft keyboard) follows each window's own focused widget. → follow-up
- An `App` hook to render world screens into textures (the owning renderer ignores `setTarget`). → follow-up
- Circular masks for live widget subtrees without a texture (a minimap of live UI needs the render-to-texture path). → follow-up
- Occlusion of anchors by scene depth is the host's job through `nullopt`. → non-goal
- ~~`Minimap.rect` uses a shared tag~~ → fixed in the 3f final review: the tag mechanism and the `Minimap.rect` rule are gone.
- Minimap markers with `clampToEdge = false` can poke past the shape; `Compass::setMarkerBearing` stores non-finite bearings (skipped at paint). → follow-up
- Edge anchors: with an inset of 0 half the arrow is outside the bounds; a layer smaller than twice the inset stacks edge anchors at the centre (undocumented in the header); NaN in Edge mode has no test of its own; an exit ghost stays at its pre-hide position while the target moves (intended). → follow-up
- A hidden `TransientLayer` resumes only on its next paint, so a culled layer stays frozen (documented). Transient scale, opacity and draw order are not checked in paint output. → follow-up
- `inputRedirectChanged` is emitted outside a `DispatchGuard`; `flushDeferred`'s `removeNow` is not in a try and a throwing destroyed handler in `~DispatchGuard` terminates (pre-existing). → follow-up
- Test nits: a comment in `test_world_screen.cpp` claims "other keys are not taken" untested; the Vulkan crispness test uses `std::getenv` (precedent in the vk tests). → follow-up
- From the final re-review: if an `inputRedirectChanged` slot throws while a world screen takes focus outside a dispatch, the screen holds focus but nothing inside it is focused (back still works); `leaveFocus` is not hardened the same way, so `left` fires late after a throwing slot; a Circle minimap paints no focus ring if a host makes it focusable. → follow-up (3g)
- Theme parts start from the token font family, so `Compass { font-family: X }` does not reach `Compass::label` (the fallback only covers an explicitly empty family); making parts inherit the widget's family is a theme-wide change. `Signal::emit` stops at the first throwing slot, so later slots (another screen's redirect watch) miss the change. The `minimap.hpp` paint comment lacks hud.md's centre-inside marker wording. → follow-up
- `WB_REQUIRE_GPU=1` on the local NVIDIA driver fails 35 pre-existing Presenter and lifecycle cases (headless present), unrelated to 3f; RADV and lavapipe are the GPU gate. → open
- Review minors deferred during execution (the full list is in the local SDD progress log for the final review). The MSVC, MinGW, macOS and iOS CI jobs run only after the stage merge is pushed. → open (first push)

## From Layer 3g

Done (plan `docs/superpowers/plans/2026-11-28-layer3g-example-game-ui.md`; guide `docs/guides/game-ui.md`): `WorldScreen::enterFocus` and `leaveFocus` finish the focus state before rethrowing a throwing `inputRedirectChanged` slot, and a focusable circular `Minimap` draws its focus ring (Task 1); `wb::Crosshair` with spread, hit marker and four shapes (Task 2); `wb_add_app(... ASSETS <dir>)` on desktop, iOS and Android, the `sdl3::readFile` base-path fallback and the Gradle `assets` entry (Task 3); the example's core, a library that links `widgetbox::core` alone: camera, `projectPoint` and `makeProjector`, the world, the scene draw list and the lobby model (Task 4); the scene shaders and their compiled bytecode (Task 5); the game theme and the generated textures (Task 6); the menu screens and the `GameUi` flow (Task 7); the HUD, inventory, chat and the input ownership rule (Task 8); the SDL3 and headless hosts and the scripted tour (Task 9); the Vulkan host (Task 10); the Android emulator (SDL3 and Vulkan) and iOS simulator (headless) smoke modes (Task 11); the game UI guide, the Layer 3g README section, the mobile and HUD guides and these notes (Task 12). The spec's asset follow-up (§7, "theme assets packaged into the APK or bundle") is closed.

Rulings in force (3g):
- A: `widgetbox_game_ui_tests` and `widgetbox_game_ui_alloc_tests` are both created in Task 4 (the allocation case needs the allocation target).
- B: `GameWorld` exposes `struct Obstacle { wb::Vec3 centre, halfExtents; bool pillar; }` and `obstacles()` (10 crates and 4 pillars); the textures and the scene mesh need them.
- C: compiled shader names are `<source>.<spv|msl|dxil>` (for example `assets/shaders/scene_sdl.vert.spv`); the hosts load `readFile("shaders/<source>.<ext>")`.
- D: Task 7 pushed a placeholder `HudScreen` that Task 8 filled, so the flow reached the HUD before the HUD existed.
- E: `GameUi` has accessors `hud()`, `inventory()`, `chat()` and `lobby()` (null when not built) for the tour and the tests.
- The HUD is hidden while Pause is on top (`ScreenStack` hides lower screens); the pause backdrop blur still blurs the 3D scene, which is the visible effect. An overlay mode would be new `ScreenStack` API.
- The world keeps ticking while the HUD is the top screen, even with the chat open or the terminal focused; only player input is gated. Pause (the HUD not on top) freezes it.
- SDL_GPU clip space is y-up, not Vulkan's: the SDL host flips y in the scene's uniforms only and draws counter-clockwise faces front with back-face culling; `projectPoint` and the rays keep the Vulkan convention.
- The terminal image is sized from the `WorldScreen`'s `pixelSize()` (640 x 400) on both hosts, not a fixed 512 x 320, which would clip the window.
- The game starts in landscape on Android CI: the lobby's fixed columns exceed a portrait phone's width (the `TableView` pans, so it is degraded, not broken).
- Game mode on Android CI runs at half size and half density: the emulator's software GPU draws a full-window backdrop blur at about a frame a second at native size, which left too little timeout margin. The layout is density-scaled, so it is unchanged.

Open (3g):
- Vulkan on iOS (MoltenVK) is not run: the ios job builds `widgetbox_vulkan` and runs the headless SDL3 tour; the Vulkan host is not built there and `--vulkan` answers `game-ui no-vulkan`. A manual check. → open
- The compass label does not inherit a `Compass { font-family }` rule: theme parts start from the token font family (carried from 3f). Making parts inherit the widget's family is a theme-wide change. → follow-up
- `Signal::emit` stops at the first throwing slot, so later slots (another screen's `inputRedirectChanged` watch) miss the change. → follow-up (carried from 3f)
- An `App` hook to render world screens into textures (the owning renderer still ignores `setTarget`), so the example is an embedded host with its own loop and cannot be a `wb::App`. → follow-up (carried from 3f)
- Android CI's game mode does not test native resolution: it runs at half size and half density. → follow-up
- The lobby's fixed columns (630 units) exceed a portrait phone's width (about 411): the table pans. Portrait is untested on a device, and the tour assumes the header is visible. → follow-up
- The SDL 3.4.18 workaround for a surface lost during a swapchain re-creation (the host releases and claims the window again, `host/host_sdl3.cpp:462-476`) was written from an emulator trace and has not been observed firing on a device. → open
- `wb_add_app`'s desktop asset copy runs only when the target is relinked, so editing an asset and building without a relink leaves the old copy beside the executable. → follow-up
- `sdl3::readFile`'s base-path fallback also fires when the working directory holds the file but it was rejected (too large). → follow-up
- Hosts: the Vulkan device loss stops the example (it does not recover); the minimised path waits for the device idle every frame. → follow-up
- A screen that overrides `typeName()` gets no `Panel.<tag>` theme rules; the example's menu screens keep the type `Panel` for that reason (found in Task 8's review, when the pause menu's blur and pop-in rules did not match). → note
- The `TransientLayer.damage` glow costs one full-window offscreen pass and two blur passes while numbers are live; a phone that struggles should shrink or drop it. → note
- `example_hud_demo_smoke`'s PASS regex uses `(.|\n)*`, which can backtrack exponentially on non-matching output (the game UI smokes use `.*`). → follow-up
- Review minors deferred during execution (the full list is in the local SDD progress log for the final review). The MSVC, MinGW, macOS and iOS CI jobs run only after the stage merge is pushed. → open (first push)

## From Layer 4a

Done (plan `docs/superpowers/plans/2026-11-29-layer4a-gestures.md`; guide `docs/guides/gestures.md`): `clicks` counted per touch finger (Task 1); `GestureSettings`, `PlatformBackend::gestureDefaults()` for the SDL3 platform, `HapticsBackend` and `Context::haptic`, with the touch long-press drags and ScrollArea's slop reading them (Task 2); `GestureRecognizer`, `Widget::addGesture` and the per-window arena with the eight arbitration rules, `requireToFail` and `recognizeWith` (Task 3); `TapRecognizer`, `LongPressRecognizer`, `DoubleTapRecognizer`, `PanRecognizer`, `SwipeRecognizer` and `detail::VelocityTracker` (Task 4); `PinchRecognizer` and `RotateRecognizer` (Task 5); the built-ins' turns in the arena: ScrollArea pan, fling, drag press and long press (Task 6); overscroll bounce and stretch with the `overscroll` theme property and `Widget::childrenPaintTransform` (Task 7); the allocation tests (Task 8); the smoke app's tap, long press and haptic checks (Task 9); the game UI's look and zoom camera (Task 10); the guide, notes and README (Task 11).

Rulings in force (4a):
- Recogniser positions are in the frame `handleEvent` receives: window-relative layout units for an untransformed widget, mapped through `Widget::mapFromWindow` under render transforms. They are not relative to the widget's top-left.
- A second finger fails a Possible one-finger recogniser, but a `ScrollArea` still pans its own finger past its slop (unchanged behaviour); only recognisers with `minPointers() >= 2` make enclosing ScrollAreas forget their pointers.
- A capture move (including a capturer re-capturing its own press) or a drag start claims the pointer: every recogniser tracking it fails.
- A pan and a pinch or rotate on one widget auto-link (`recognizeWith`); a tap and a double tap on one widget auto-link (the tap waits and is never lost). Across widgets the link is the app's.
- Built-in turn: inner recognisers are offered a Move first; when a ScrollArea's pan or a drag press would start at it, the area or source and the recognisers outside are not offered it, and its capture claims the pointer. A long press yields at its deadline to an inner pending drag (a drag source, or a drag-enabled item view's row drag).
- `PanGesture.pointers` is the tracked count, `pos` the current centroid, translation counts from the Down and stays continuous across a finger joining or leaving. `PinchGesture::scale` is cumulative from 1, so a consumer zooms by `scale / last`. Rotation is clockwise-positive with y down.
- Overscroll: lifting on an overscrolled axis springs back from rest (no fling); `flinging()` is true during the spring, so a tap during a bounce catches it and clicks nothing; `stopFling()`, `setScrollOffset`, reveals, the wheel, keys and thumb drags snap it to 0. `Overscroll::Platform` inside `GestureSettings` is treated as Off. Stretch is paint-only (hit-testing ignores it) and the scrollbar thumb does not move during overscroll. An unknown `overscroll:` word in a theme is an Error, like every keyword property (the file is rejected and the last good theme stays).
- `detail::VelocityTracker` holds 64 samples (ScrollArea's fling results are unchanged) and is allocated once, at recogniser creation.
- `wb::App` touch overscroll and the touch slop and long-press values follow the platform defaults; a bare `Context` keeps `Overscroll::Off`, 0.5 s and 8.
- The game UI's camera is a transparent `Panel.camera` under the HUD with a one-finger `PanRecognizer` and a `PinchRecognizer`; the mouse stays on WASD. Tour order: desktop and iOS `hud camera ...`, Android `hud lifecycle resized camera fired`.

Open (4a):
- Trackpad pinch and Ctrl+wheel zoom are not recognisers: they arrive as wheel events. An app maps them itself. → follow-up
- Stretch is paint-only: hit-testing and the scrollbar ignore it. By design. → note
- The platform gesture values (long-press time, slop, double-tap time and slop, overscroll style) are constants per platform until Layer 4d queries the OS. → 4d
- The iOS long press is a manual check (`mobile.md` section 10, item 8): simctl cannot hold a touch. → open (4b adds item 9 for touch selection)
- Reduced motion for the overscroll spring (and a `GestureSettings` field for it). → done in 4c (through the context-wide `Context::reducedMotion()`, which turns `ScrollArea::overscrollStyle()` off, instead of a `GestureSettings` field)
- Real haptics: no platform implements `HapticsBackend` yet (the smoke app logs). → 4d
- Long-press context menus and selection handles for TextField and TextEdit; a selection-handle placement field in `GestureSettings`. → done in 4b (`GestureSettings::selectionHandles`)
- MSVC, MinGW, macOS and iOS were not run for 4a; they run in CI after the first push. → open (first push)
- Fixed in the final review: `suspend` cancels a scheduled settle and forgets every pointer, won ones too (Important 1); a pan's `Ended` carries the Up's position (2); a pinch measures its span, and a rotate its angle, only once the fingers are a layout unit apart (3); a drag-enabled item view's touch row drag takes its rule-7 turn, so a pager keeps out of cross-axis row drags (4). Also `TableHeader` follows a horizontal bounce, and the theme-parse test name says "rejects". → done
- Shipped minors, open → follow-up:
  - Arena tests missing for some claim, settle and destroyed-other paths; `suspend` opens a guard with no arena; `dropWhere` stops ancestors on a hit target that went (now documented); the retired-recogniser list keeps its capacity; SUBCASE structure of the arena tests.
  - Recognisers: `skippedWaiter_` is a member, not an out-parameter; untested: pan continuity with `setPointers(1, 2)`, a Cancelled pan's velocity, a rejoin with DoubleTap first, `beforeDown` with a null target.
  - Pinch and rotate duplicate their sampling; the pinch span is computed twice; the pan-rotate link test is thin; no negative ScrollArea-forget test; no linked pan-pinch test with finger 2 lifting first.
  - Built-ins: a widget that bubbles its Down but consumes its Moves; `innerDragPending` ignores `dragPressReady`; the arena `dynamic_cast`s `LongPressRecognizer` (a `yieldsToInnerDrag` hook later).
  - Overscroll: an inward flick out of an overscroll is dropped (iOS carries it; polish pass); a second finger's lift releases a held bounce; `placementOffset` reads the live style; the Move path restates `userScroll`; no TextEdit overscroll, far-edge stretch or ItemView draw-list tests; the scrollbar thumb stays still during overscroll.
  - Smoke app: its script header, include order, and a permissive no-tap check.
  - Game UI: the tour logs the absolute yaw; the tour's press point is not checked against the controls; the menus/chat test does not resume.
  - API: `setEnabled` and `setAcceptsMouse` return the base type; auto-links have no unlink; rule 5 checks only the hit target (a composite focusable container with a hit-testable, non-focusable child inside a tappable card lets both act).

## From Layer 4b

Done (plan `docs/superpowers/plans/2026-11-29-layer4b-touch-selection.md`; guides `docs/guides/gestures.md` section 9, `docs/guides/mobile.md` section 14, `docs/guides/theming.md`):
- Task 1: the touch hold in the window: `Widget::acceptsTouchHold`, `touchHeld`, `touchContextPress`; menu and handler holds, the at-Up rule for drag sources.
- Task 2: `GestureSettings::selectionHandles` (`Teardrop` / `Lollipop`) and the SDL3 platform defaults.
- Task 3: `SelectionHandle`, `EditBar` and the `TouchSelection` controller (internal), with their theme rules.
- Task 4: touch selection in `TextField`: word hold, drag by words, handles, caret handle, edit bar.
- Task 5: the same in `TextEdit`, plus the bar hiding while a touch scroll or fling moves the field or an enclosing `ScrollArea`.
- Task 6: `CodeEditor` and its gutter (line-number hold selects the line; other columns emit `gutterPressed` with button 2).
- Task 7: steady-state allocation tests for holds, selection and the bar; `PlatformBackend::hasClipboardText()` (default `!clipboardText().empty()`; SDL3 uses `SDL_HasClipboardText`).
- Task 8: the device test on Android (hold, drag handles, edit bar) in the mobile smoke app.
- Task 9: the guides, these notes and the README.

Rulings in force (4b):
- A Down while another finger is held arms no hold; a hold arms only when the finger's capture is still the target or an ancestor, so a menu-bar dropdown opened by touch is never replaced.
- `TabBar` and `TableHeader` touch long-press drags count as drag sources for the hold-then-lift menu rule; a handler hold drops every pending touch drag on the path.
- The edit bar hides while a touch pan or fling scrolls the field or an enclosing `ScrollArea` and returns when it ends; wheel scrolling moves it instead. A touch Down outside the field whose pan scrolls an enclosing `ScrollArea` brings the selection back after; a tap elsewhere hides it for good.
- Empty text shows only Paste; whitespace in non-empty text shows Paste and Select All. A read-only `TextEdit`'s bar is Copy, Select All, More.
- An unfocused `NumberField` arms no hold (a touch drag still scrubs), also under an ancestor's context menu.
- A Down taken by a built-in continuous drag control arms no hold, so an ancestor's menu (a `PropertyGrid` row's) never takes over a slider held still then dragged; click-type targets (a `Button`) keep the menu hold (F-I1). The `PropertyGrid` name divider, `TableHeader` column resize and floating `DockFrame` edge resize mark too (the fix round before merge).
- A menu hold opens the menu its walk resolved: after the `touchContextPress` calls it runs the hold's walk again and opens that menu only if the same owner answers, so a modal a press handler opened stops it and a `contextMenuFor` that depends on the press is asked after it. A non-focusable `TextEdit` inside a panel with a menu shows the panel's menu and keeps its caret (its `touchContextPress` does nothing while it is not focusable and has no menu of its own; with a host menu set by `setContextMenu` it owns the hold and its caret moves).
- `acceptsTouchHold` is false on a `TextField` or `TextEdit` that is not `focusable()`, and such a `TextEdit` passes a touch hold's menu question to its ancestors instead of answering its own edit menu (a context click still opens it), so nothing arms unless an ancestor's menu applies (F-I2).
- An at-Up menu hold (over a pending drag press) uses `max(touchSlop, kLongPressSlop)`, so a Move between the two neither disarms the menu nor starts the drag.
- A mouse or pen press on a handle or the bar hides everything and is consumed.
- A hold on the code gutter's line numbers selects the line and emits no `gutterPressed`; other gutter columns emit it with button 2.
- The overlay widgets are created once per host and shown or hidden, so steady state allocates nothing.
- `PlatformBackend::hasClipboardText()` is public API (additive; the default keeps existing backends working).

Open (4b):
- No magnifier, by design. → note
- No edit-bar customisation API beyond More (no app-supplied items). → follow-up
- Selection-change haptics per stop while dragging a handle or the hold's drag are not done (only the grab and the hold tick). → 4d with real haptics
- The iOS hold and touch selection are manual checks (`mobile.md` section 10, items 8 and 9). → open
- CI after the merge: every job green on 440e374 except Android, whose smoke holds were sent as two adb shells around a host sleep; on CI's starved emulator (LowMemory) the app took them as taps. The holds are now one device shell with a 2 s hold (52224d2, 3f1e129), and Android is green on 3f1e129. → done
- No public opt-out of the touch hold for custom continuous-drag widgets under an ancestor's context menu: the built-in ones (`Slider`, `Splitter` handles, the `ColorPicker` areas and strips, `VirtualStick`, `TouchButton`, a `NumberField` or `DragLabel` scrub press, a `PropertyGrid` name divider, a `TableHeader` column edge, a floating `DockFrame` edge) mark their Down internally (`detail::HoldHook`), so held still then dragged they keep dragging; a custom drag widget held still under a menu still opens it and gets a Cancel (ruling F-I1). → follow-up (public API)
- No touch selection in text that cannot take focus (a `TextField` or `TextEdit` whose `focusable()` is false, e.g. a read-only chat log): its hold is not accepted, so a resting finger stays a pan (ruling F-I2). → follow-up
- A `TextEdit` that cannot take focus ignores touch holds, so its custom gutter columns no longer emit `gutterPressed` (button 2) on a hold; a focusable editor's are unchanged. → follow-up
- The `PropertyRow` grip press (an array element's drag handle) is not a registered drag press, so under the grid's menu a grip held still then dragged opens the menu instead (out of scope for 4b). → follow-up
- `TextEdit` has no protected `dismissTouchSelection` for subclasses (as `TextField` has). → follow-up
- A floating `DockFrame` moved by its tab strip (a move, not an edge resize) does not mark its Down, so under a menu a strip held still then dragged opens the menu. → follow-up
- The touch hold (and `LongPressRecognizer`) time from when the app handles the press (a Context timer), not from the platform's event time, so an app stalled across a whole hold gets the press and release in one update and sees a tap. Taking SDL's event timestamps would fix it. → follow-up (input timing)
- A host's press and scroll-motion observers stay registered after its selection hides (they answer `wantsPresses()` false, so a Down costs no hit test, but the lists keep them until the host goes). → follow-up
- Review minors, open → follow-up:
  - No test for the `TableHeader` branch of the pending-drag check; the menu walk does not skip removal-pending widgets (the deadline re-check covers it); a handler path `moveCapture` to a removal-pending handler sends a needless Cancel; a redundant `|| none` in the handler branch; drag presses are dropped before a `moveCapture` that can fail (rare).
  - `sdl3.hpp`'s `gestureDefaults` comment lists the constants then appends `selectionHandles` after the haptics sentence.
  - A scoped theme's radius on first placement uses the window theme until the next layout; the `ensureWidgets` and `barItemTapped` comments were inaccurate (fixed in the final review wave); `~TouchSelection` drops an owed drag-end without telling the host; `placeHandle`'s y clamp uses an untested `end.h * 0.5f`; `windowChanged` runs `dropFinished` placement against the old window before `hideAll` (harmless).
  - The press hook runs a hit test on every Down once any field has shown touch selection; the `focusedByThisDown_` clear is untested; `input.cpp`'s press loop has a redundant `wanted &&` and calls `wantsPresses` twice per observer.
  - The ancestor-area "bar returns at rest" case is not pinned independently; `fillBar` calls the user-overridable `contextMenuFor` inside `ScrollArea::noteMotion`.
  - The code gutter tests probe columns with 1-pixel mouse clicks (fragile); the Go to Definition test does not assert the menu closed before the More tap and assumes More is rightmost; a redundant `setSelection` in the folding test and an unused `positionAt` in the line-number hold path.
  - `collectCopy` is an insertion sort, O(k^2) per line, for pathological multi-cursor input and leaves `copied` half-built on a throw (benign); the caret handle's timeout is not counted in the alloc cycle.
  - The smoke app includes `src/core/touch_selection.hpp` inside the sorted `<widgetbox/...>` block; the Android `hold_points` read right after the keyboard closes could be stale.
  - gcc-15 `-Wshadow` on `items` and `caretEnd` params: checked by the gcc-15 proxy run in Task 9.

## From Layer 4c

Done (plan `docs/superpowers/plans/2026-12-01-layer4c-keyboard-safe-areas-settings.md`; guides `docs/guides/mobile.md` sections 5, 7, 16 and 17, `docs/guides/theming.md` section 4):
- Task 1: text-size following: `TextScaleSettings`, `Context::setSystemTextScale`, `textScale()`, `fontFactor()`, `PlatformBackend::textScaleDefaults()` (on for Android and iOS), built-in widgets clipping what no longer fits. A look change on every platform: `Button` and `Toggle` (`Checkbox` and `Radio`) now elide single-line text that does not fit with an ellipsis; text that fits never elides.
- Task 2: reduced motion: `setSystemReducedMotion`, `setReducedMotionOverride`, `reducedMotion()`, `Animator::StartOptions::essential`, overscroll off.
- Task 3: the system appearance: `setSystemAppearance`, `Context::followSystemAppearance`, `setTheme(theme, seconds)` with the blend, `App::followSystemAppearance(ThemeFile&, ThemeFile&, float)`.
- Task 4: `SafeAreaBleed`, `Widget::setSafeAreaBleed`, `backgroundRect()`, built-ins that paint a whole-box fill on it.
- Task 5: keyboard avoidance in the Context: `Window::setKeyboardRect`, `keyboardRect()`, `keyboardLift()`, `rootRect()`, `keyboardChanged`, `setKeyboardAvoidance`.
- Task 6: `widgetbox::native` (`native::Platform`, the pure conversions) and `wb::App`'s wiring; Windows, macOS and the Android and iOS observers.
- Task 7: Android: the Java `WidgetBoxNative`, the keyboard rectangle in window coordinates, per-app `windowSoftInputMode`, settings restore in the smoke.
- Task 8: iOS: the keyboard rectangle through the window scene's screen, a zero-height text input area so SDL's view shift is off, floating keyboards report none.
- Task 9: the example screens under the keyboard and large text, steady-state allocation checks.
- Task 10: the guides, these notes and the README.
- game_ui opts out of the system text size (`game::useFixedTextSize`, called by the `GameUi` constructor, so every host), as games often do (spec §2.6); its test starts from a phone's followed text size of 2 and checks the HUD's layout equals scale 1.

Rulings in force (4c):
- Bleed follows the moved edge (T5-C1, superseding the first P1 ruling that a lifted header does not bleed): a side bleeds when it lies on `Window::rootRect()`'s edge (the content rect moved up by the keyboard lift), and bleed only grows the box (min and max against the window's edges). So a header lifted less than the top inset still reaches y 0 (no gap under the status bar), one lifted past the window's top keeps its own box, and a lifted footer still reaches the window's bottom behind the keyboard. Built-ins that paint a whole-box fill from `bounds()` use `backgroundRect()`; part boxes stay.
- Avoidance is keyed on the input area relative to its widget, not its window position, so a list the user scrolls is not scrolled back; saved offsets return when the keyboard hides or no target remains, not on focus moves between fields. The focused widget itself is a scroll candidate (a `TextEdit` scrolls its own content first).
- A paused animation is reduced when resumed. Exits always end under reduced motion, even endless ones, so a removed widget goes. `reducedMotionOverride()` is public beside its setter.
- Both `setTheme` overloads and `unloadTheme` of a followed file stop following the appearance. `unloadTheme` of the current file when it is not followed (it stayed current under `Unknown`) keeps following and shows the followed theme (the dark one while `Unknown`) through the internal `detail::FollowedThemeHook`. State changes during a blend start from the blended values; a non-finite time snaps.
- `native::Platform` stores OS values as pending (the latest wins) and posts one wake; the host polls. Windows drops the message hook (it could not chain) and re-reads on focus gained and foreground.
- Android: `windowSoftInputMode` is a Gradle manifest placeholder per app (default `adjustResize`, `game_ui` `adjustPan`); the keyboard rectangle is derived from screen geometry in window coordinates.
- iOS: a keyboard whose frame does not reach the view's bottom edge (floating, undocked, split) reports none.
- `sdlTextInputArea` gained a defaulted zero-height flag instead of a second overload; `native::attach(WindowId)` and `detach(WindowId)` and `viewOfWindow` are public.
- A text field's own clip satisfies "nothing paints outside its content rect", so no eliding was added to `TextField`; a `Label` keeps clipping.

Open (4c):
- Linux has no system text size or reduced motion until the runtime-loaded D-Bus settings portal. → 4f
- macOS has no system text size (the factor stays 1). → note
- Windows re-reads the text size and reduced motion on focus gained and on foreground only: WM_SETTINGCHANGE is a sent message SDL's hook never sees. → note
- Time-driven effects and animated skins keep moving under reduced motion; `AnimationBuilder` has no `essential()` setter (only `Animator::StartOptions::essential`). → follow-up
- During a theme blend the window background clear switches at once; only widget styles blend. `loadTheme` or `setTheme` after `followSystemAppearance` stops following (documented). → follow-up
- The keyboard lift is not animated (instant). → follow-up
- The text-scale opt-out is per `Context`, not per subtree: a game cannot keep its HUD fixed while its menus follow. → follow-up
- Keyboard avoidance limits: a text field in an `openAt` or `openNear` popup is not moved by the lift; touch-selection handles and the edit bar can hang behind the keyboard (8-unit margin); a fixed-height `TextEdit` is the scroll candidate even when only an outer `ScrollArea` could clear it; the last field of a form can end short of the margin by the clamp to the keyboard height. → follow-up
- Android: `windowSoftInputMode` is per app through the Gradle `wbApps` map; `wb_add_app` should expose it. → 4g → done in 4g (`wb_add_app ANDROID_SOFT_INPUT <resize|pan>`)
- Android API 35 and later (edge to edge) and API 26 to 29 are not run on a device. On API 26 to 34 `adjustResize` shrinks the window and the keyboard rectangle lies at its bottom edge. On API 26 to 29 a top split-screen window may report a keyboard that is not there (harmless for avoidance). One `native::Platform` (so one `wb::App`) per process on Android. → open
- iOS: an iPad floating, undocked or split keyboard reports none. The iOS keyboard behaviour is a manual per-release check (`mobile.md` section 10, item 3). → open
- A keyboard change or a theme switch allocates in Row, Column and ScrollArea layouts (`resolveBox` returns a vector; `TextField` recomputes caret stops on a font change); steady-state frames allocate nothing. Pre-existing. → follow-up
- Five core test files (dock_os, dock_space, item_view_input, property_grid, tree) abort under a local ASan build with stack-use-after-scope in test-only lambdas; CI runs no ASan core job. Pre-existing. → follow-up
- The game-mode Android smoke teardown may lose its `wm size` and density resets before the emulator is killed (local AVD only). → follow-up
- The Windows, macOS and iOS native code and the Android Java were not run on those systems in 4c; they run in CI after the push. → open (first push)
- The native module has no OS query yet for the gesture constants (long-press time, slop) or real haptics; 4d adds them to it. → 4d

## From Layer 4d

Done (plan `docs/superpowers/plans/2026-12-01-layer4d-platform-housekeeping.md`; guides `docs/guides/mobile.md` sections 3, 9, 10, 18 and 19, `docs/guides/embedding-sdl3.md` section 11):
- Task 1: `Context::trimMemory()` and `MemoryTrimReport`, `FontProvider::trimMemory(std::span<const TextureId>)`, `RendererBackend::trimMemory()`, `Context::setTextureReloader`, `Signal<TextureId> Context::textureReloadFailed`.
- Task 2: real haptics: `native::Platform::haptics()` (Android `performHapticFeedback`, iOS feedback generators, macOS `NSHapticFeedbackManager`), a Selection tick per caret stop of a dragged touch selection handle.
- Task 3: the SDL3 and Vulkan renderers trim; `wb::App` trims on `LowMemory` and keeps `lastTrim()`.
- Task 4: idle pacing: a sweep over every built-in widget (`tests/core/test_idle_rest.cpp`), idle frame counts on a device, the extended smoke input (`-DEXTENDED=ON`, the `workflow_dispatch` input `extended`).
- Task 5: the system picker seam (`detail::PickerImpl`), `sdl3::writeFile`, `phonePlaces()` (the app's storage first in `places()`).
- Task 6: Android activity re-creation keeps the app running (the `Context`, the widgets and `main` survive).
- Task 7: the Android system picker through SDL's file dialog (Open, OpenMultiple, Save).
- Task 8: the iOS document picker (Open, OpenMultiple, Save, SelectFolder).
- Task 9: the guides, these notes and the README.

Rulings in force (4d):
- T1-Q1: a reload that fails surfaces as `Signal<TextureId> Context::textureReloadFailed`, queued and emitted in the next `update()`, once per texture (the first failure only). Core has no warning path, so `wb::App` logs it.
- T1-Q2: the font hook is `trimMemory(std::span<const TextureId> inUse)`; the Context passes the ids every window's last draw list uses, and the provider drops the other pages (it must change `atlasGeneration()` if it frees anything).
- R2: re-creation has no public hook. `wb::App` logs `wb::App: activity re-created` and the smoke waits for that line.
- T4-A: `Effects::timeDriven` counts as an endless animation the app started: an exception to idle rest, not a bug.
- T4-B: the iOS idle smoke step checks idle-rest plus 5 s with no frame, because `simctl` cannot inject a tap; the input-wakes-a-frame half runs on Android only.
- T6-dpi: after a density re-creation the density is stale (SDL reads it once). A documented limit; the follow-up is the native module reporting the new activity's density.
- T7-b: if the Android picker fails synchronously while starting, it declines (`showSystemPicker` returns false and the WidgetBox dialog opens) instead of answering not-accepted.
- iOS Save picks a folder and answers `<folder>/<defaultName>`; with `confirmOverwrite` (the default) a taken name becomes the first free `<stem> (n)<ext>` (FR-I1), and a `defaultName` that is not a plain name (empty, `.`, `..`, a separator) declines. The iOS picker is `modalInPresentation`, so it closes only through Cancel or a pick. Android Save uses DocumentsUI with the default name filled in. Android SelectFolder declines.

Open (4d):
- Android SelectFolder needs a tree-URI file system (`ACTION_OPEN_DOCUMENT_TREE` answers a tree URI that `readFile` and `writeFile` cannot walk). → follow-up
- The desktop system pickers (the OS's own dialogs) are not used: the WidgetBox dialog opens on Windows, macOS and Linux. → note
- The iOS picker is a manual per-release check (`mobile.md` section 10, item 10); CI presents it and cancels it through a test hook only. → open
- The smoke app needs a manual-picker mode (a button per `FileDialogMode`), so the per-release iOS picker check needs no code change; today item 10 asks the tester to add a snippet to an app. → follow-up
- The nightly schedule for the extended steps is deferred. → 4g → done in 4g (`.github/workflows/nightly.yml`: a nightly run of the phone jobs with the extended steps, and the store jobs, when `main` changed)
- The GPU's idle eviction does not run while the window is at rest (no frames), so `LowMemory` is the only trim then. → note
- An Android app that minifies with R8 must keep WidgetBox's Java (`-keep class org.widgetbox.app.** { *; }`: `WidgetBoxActivity.setNextDocumentTitle` and `WidgetBoxNative`'s JNI entry points) and SDL's (SDL's own `proguard-rules.pro`) until the project ships consumer rules; without them Save has no suggested name, or the native module fails to bind. → follow-up
- Embedded hosts get the WidgetBox dialog on phones: the system picker needs a Context to post to (`ContextLink`, internal, wired by `wb::App` only). A public `sdl3::FileSystem::bindContext(Context&)` would let them use it. → follow-up
- `done` (and its captures) may be destroyed on the picker's thread (Android UI, iOS main) when the Context is gone before the answer. → follow-up
- Density is stale after a density re-creation (T6-dpi, above). → follow-up
- Review minors parked from the 4d tasks: T1 `glyph_cache.hpp` comment on `forgetDroppedPages`, and the "renders the same frame" core test compares vertex counts only; T2 a pending haptic survives a suspend and resume between two polls, and the smoke's `LogHaptics` is destroyed before the App; T3 Vulkan `trimMemory` mutates render-thread state from the UI thread (documented), no GPU test trims with work in flight, no App test of `LowMemory` while suspended; T4 the fling-into-edge case does not require the overscroll; T6 a failed surface re-claim is retried every frame without a log; T7 the smoke's focus-race fix covers only step 11's first tap. → follow-up
- Not run on a device: the iOS and macOS haptics, the iOS picker, Windows. They run in CI after the push. → open (first push)

## From Layer 4e

Done (plan `docs/superpowers/plans/2026-12-02-layer4e-accessibility-mobile.md`; guides `docs/guides/accessibility.md` (new), `mobile.md` sections 10 and 15, `embedding-sdl3.md` section 12, `hud.md` section 6b):
- Task 1: the model (`<widgetbox/accessibility.hpp>`: `AccessRole`, `AccessAction`, `AccessInfo`, `AccessNodeId`) and the widget API (`describeAccessibility`, `performAccessibilityAction`, the part virtuals, `setAccessibleName`, `setAccessibleDescription`, `setAccessibleRole`, `setAccessibilityHidden`, `notifyAccessibilityChanged`).
- Task 2: the lazy `AccessTree` (one root per shown OS window), batched `AccessEvent`s to an `AccessibilityBridge`, the 0.5 s value throttle, `Context::requestAccessibilityAction`, `announce` and `dumpAccessibilityTree`; `accessibilityPartLimit` bounds every part call.
- Tasks 3 to 7: every built-in widget describes itself: the basic widgets and text fields; overlays, editor chrome, docking, the property grid and the colour picker (toasts stay above a modal); `TextEdit` and the code editor (value copied only on change; scroll actions page the view); virtualised views by absolute row index (`accessibilityFirstPart`, `accessibilityPartParent`, `accessibilityPartOfChild` for delegate widgets; grids report rows and columns); game widgets (`Crosshair` and `TransientLayer` hidden), world screens under their host (`WorldScreen::setAccessibilityProjection`), the reference HUD allocating nothing with a reader. The tree survives a throwing describe or projection.
- Task 8: `native::Platform::accessibility()`, the pure platform mappings (`androidClassName`, `androidActions`, `iosTraits`, `AccessIdMap`, the UTF-16 offset helpers) and the Android snapshot.
- Task 9: TalkBack through `WidgetBoxSurface` (SDL's `createSDLSurface` hook, SDL unpatched) and `WidgetBoxAccessibility`, an `AccessibilityNodeProvider`; the `uiautomator` step in the plain Android smoke and the re-creation step in the extended one.
- Task 10: VoiceOver through `UIAccessibilityElement`s on the SDL view, custom actions (including collapsed containers'), the adjusted value spoken; the `a11y-elements` marker in the extended iOS smoke.
- Task 11: the example tree walk (`WIDGETBOX_APP_A11Y_CHECK=1` in `wb::App`, set by every example smoke test; `tests/examples/game_ui/test_accessibility.cpp` in-process), names for every nameless interactive node it found in the examples, built-in fallback names (`TabBar` "Tabs", `ScreenStack` from its top screen else "Screens", `PropertyGrid` "Properties" and its editors after their rows, `Menu` from what opened it, an unnamed `Popup` from its anchor, the `ColorPicker`'s and `FileDialog`'s fields), and the guides.

Rulings in force (4e):
- W1: the tree has one root per shown OS window; a world screen's tree hangs under its projection host's root (else the first OS window's) as a Group named by its title; with no OS window it keeps a root of its own.
- W2: `WindowKind::Preview` windows (drag previews) are not in the tree.
- F1: a task may modify the shared pure files its text names even when its Files list omits them.
- E1: the example walk covers every example that runs through `wb::App`, plus game_ui in-process; embedded and vulkan_embedded are walked only if cheap.
- T6-abs: view parts are identified by absolute row index (limit `count()`, part i = row i), with a first-part hook, so a row keeps its node id while scrolling.
- T6-grid: a grid reports rows = ceil(items / columns), rowIndex = i / columns, columnIndex = i % columns.
- T8-seams: the Android seams (notify set at construction, a pure `androidActionRequest`, `~Platform` clearing the shared access, `utf16Of` for Java text) and the iOS seams (`detail::AppAccess`, the platform-macro test guard, `WB_NATIVE_IOS_ACCESS_ELEMENTS` by `target_compile_definitions`) are hardened where they are consumed.
- T11-walk (this task): besides the end-of-run walk the brief asks for, `wb::App`'s checking bridge walks the tree at every flush that has events, each failure logged once, because the editor shell's smoke run ends behind its modal Quit dialog (8 nodes at the end against 142 during the run). The examples that drive `iterate()` themselves return their own exit code, so every example ctest also fails on the log line (`FAIL_REGULAR_EXPRESSION "wb::App: a11y: "`).

Open (4e):
- Desktop screen readers (UI Automation on Windows, NSAccessibility on macOS, AT-SPI on Linux): `native::Platform::accessibility()` is null there. → done in 4f
- iOS character navigation in text fields needs `UITextInput` on the elements; VoiceOver reads and activates a field but cannot move by character or word. → follow-up
- The uv-to-screen projection for world screens is the host's to supply (`setAccessibilityProjection`); the game_ui terminal and the HUD demo's World tab show the pattern, and no helper builds one from a camera. → follow-up
- R8: `-keep class org.widgetbox.app.** { *; }` already covers the new `WidgetBoxSurface` and `WidgetBoxAccessibility` (both in `org.widgetbox.app`, verified); `mobile.md` section 19 names them. Consumer rules are still a follow-up (4d's item above). → follow-up
- Manual TalkBack and VoiceOver have not been run: the checklist is `mobile.md` section 10, "Screen readers". The smoke app has no toast, dialog or list context menu, so items 6 to 8 need the snippet there; a screen-reader mode in the smoke app would remove it. → open (first release)
- The extended iOS job must show `WB_SMOKE a11y-elements=<n> first="..." tap=1` (Task 10's `.mm` was only syntax-checked against stub UIKit headers on Linux). → open (first extended iOS run)
- E1: `examples/embedded` and `examples/vulkan_embedded` are not walked: they run their own loops without `wb::App`, and the walk is internal to `app.cpp`; a public walk helper (or a `dumpAccessibilityTree`-based check, whose dump lists states but not actions) would cost more than the ~30 lines the ruling allows each. Their ctests set the variable, which they ignore. → follow-up
- iOS limits: collapsed containers' names are not spoken (announce a modal dialog's name on ScreenChanged); VoiceOver focus does not follow keyboard focus; no `PageScrolled` after a scroll; RTL horizontal scroll not mirrored; duplicate "Menu" custom-action names when an element and an unnamed ancestor both offer it; a foreign ValueChanged between an adjustment and its action can speak the pre-action value; the speak-value announcement can interrupt an app announcement. → follow-up
- Android limits: on API 26-29 the values of non-text nodes are silent (no `stateDescription`; a `contentDescription` fallback); node fields are read across separate locked reads (can tear); `FindClass` String per call; stylus hover under touch exploration; `CollectionInfo` uses 1 for an unknown dimension and never flags a tree hierarchical. → follow-up
- Views: table part ids shift when columns are shown or hidden; grid positions follow the current column count; delegate widgets are nodes only while their row is bound, and their rects (and completion rows') are unclipped; a wide table offers a row's ScrollForward permanently; the tree's Expand reads the model between key and expand without a guard. → follow-up
- Actions are queued until the next `update()`: `requestAccessibilityAction` (and Android's `performAction`) answer whether the node lists the action, not whether it did anything. → note
- A world-screen projection must not throw; its exception is deferred to the next `update()` (a describe that always throws surfaces every second update). → note
- Review minors parked from the 4e tasks: T1 `notifyAccessibilityChanged` is a no-op outside a window; T2 `runAction` ignores the modal region at run time, live nodes re-announce when a modal closes, `Window::setTitle` does not mark the window changed, `dumpAccessibilityTree` builds outside a `DispatchGuard`, `AccessTree`'s constructor is public, two lines over 100 columns, `node()` returns a stale cached part until the next flush; T3 no test of actions on a disabled widget, NumberField and ComboBox `SetText` do not emit `submitted`, an unnamed `Image` with a tooltip is dropped, `Collapse` lacks an `enabled()` check; T4 part actions address tabs and handles by position, ToolbarOverflow Activate should open from the keyboard path, the hue can read 360 degrees, the base Activate is listed on disabled focusable widgets; T5 `TextEdit` `SetText` with the same text records an undo step; T7 the `AccessNode` window and rect docs, the fallback host ignores hidden roots, `ButtonPrompt` describe allocates, the dump calls the projection outside a `DispatchGuard`, no test destroys a projected `WorldScreen` with a reader active; T8 the TSan snapshot test does not guarantee overlap; T9 the announcement-only root test can pass vacuously, `ids_` read outside its mutex (host thread only); T11 the walk's built-in names are English strings (as "More", "Map" and "Compass" before them). → follow-up

## From Layer 4f

Done (plan `docs/superpowers/plans/2026-12-03-layer4f-accessibility-desktop.md`; guide `docs/guides/accessibility.md` sections 9, 12 and 13):
- Task 1: `SnapshotAccessOut`, the immutable per-window snapshot the desktop bridges read on their own threads, with `Shared` carrying reader state and queued actions.
- Task 2: the shared text model (`access_text`): units, boundaries and UTF-8/UTF-16 offsets.
- Task 3: the pure desktop mappings (`access_map_desktop`: the UIA, AT-SPI and macOS role tables, patterns, states, interfaces).
- Tasks 4 and 5: Windows UI Automation (`access_win32.cpp`): providers, the `WM_GETOBJECT` subclass, events, TextPattern; the `wine` job (`-DJOB=wine`) runs the tests under Wine.
- Tasks 6 and 7: macOS NSAccessibility (`access_mac.mm`): elements on the attached view, hit testing, focus, notifications, text attributes.
- Tasks 8 to 10: Linux AT-SPI (`access_atspi*.cpp`, `dbus_loader.*`): libdbus loaded at run time, the bridge thread, Accessible, Component, Action, Value, Text and EditableText with text signals.
- Task 11: the Linux CI jobs install `dbus` and the AT-SPI test is a hard requirement on CI; the guide's desktop section, role tables and manual checklists.

Rulings in force (4f), each with its cost:
- P1: `SnapshotOptions::rebuildOnAnnouncement` dropped (no consumer). Cost: none.
- P2: the plan's expected test values follow Task 2's word rule (bytes >= 0x80 are word bytes) and corrected byte and UTF-16 arithmetic. Cost: none.
- P3: a press test's action is queued and fires at the next `update()`. Cost: none.
- P4: the AT-SPI test's private bus uses `tests/native/dbus-test-session.conf` (no service directory), so it auto-starts no service. Cost: a 10-line config file.
- T2-perf: Word and Character boundaries scan locally, not by whole-document walks (screen readers' say-all over a `TextEdit`). Cost: one small commit.
- T2-sign: `moveByUnits` returns the magnitude moved; Windows and AT-SPI negate it for backward moves. Cost: none.
- T2-newline: `\n` counts as a trailing space, so a word unit can end past a line end. Cost: Narrator's word reading can include a newline.
- T3-password: `atspiRole(const AccessInfo&)` and `atspiRoleName(const AccessInfo&)` overloads (a password `TextField` is PASSWORD_TEXT). Cost: two overloads beyond the plan.
- T4-lifetime: the UIA window holds a raw `SnapshotAccessOut*` under its mutex, nulled at shutdown; lock order window, then snapshot or `Shared`. Cost: provider calls hold the window mutex briefly.
- T4-events: a function-pointer seam over `UiaRaise*` and `UiaClientsAreListening`, so event mapping is unit-tested. Cost: one indirection.
- T4-wake: `post()` calls the host wake after releasing the window mutex; the subclass reads its owner atomically. Cost: a few lines.
- T5-follow-up: the UIA client test's time bounds fixed before its first CI run. Cost: one small commit.
- T5-textchanged: a `NodeChanged` with a changed value also raises `TextChanged`. Cost: none.
- T6-detect: the first VoiceOver query is detected by wrapping `accessibilityChildren` on the attached view's class, restored when its last view detaches; the wrap is process-wide for that class. Cost: all SDL views in the process share it.
- T6-hit: hit testing and the focused element are in the macOS bridge, not a follow-up. Cost: two more tag-gated swizzles.
- T6-anyclient: any AX client's first query activates the reader until the VoiceOver flag goes true to false (Windows and Linux also activate on a first query, but clear differently: Windows when `refresh()` finds the flag false with no UIA client listening, Linux when `ScreenReaderEnabled` goes true to false). Cost: tree upkeep where a window manager or automation tool walks AX trees.
- T6-hitcov: hit-test coverage (flipped view, `userScale != 1`, nested node) folded into Task 7. Cost: a few test lines.
- CI-mac-reader: at construction the macOS source posts the VoiceOver flag only when true. Cost: none.
- T8-guard: every Linux ctest test (sdl3 tests, example smokes, lavapipe) unsets `DBUS_SESSION_BUS_ADDRESS` and `AT_SPI_BUS_ADDRESS` (`cmake/WidgetBoxTestEnv.cmake`), and `test_main` unsets them too. Cost: a few CMake lines.
- T9-rootpath: `/org/widgetbox/a11y/<w>/0` stands for a window's root before the tree exists. Cost: one synthetic path.
- T9-folds: poll errno spin, constructor throw, `REQUIRE` off the worker thread, a consistent Peer reply, `setValue` against the float-safe range, a fake `org.a11y.Bus` test. Cost: one more test and a few lines.
- CI-a11ycheck-force: in A11Y-check mode `App` forces the reader through the native `Platform` on every platform (`Shared::forceScreenReader`). Cost: a few lines in `app.cpp`.
- T10-choices: a Text or Status node with no value serves its name as its text; `TextSelectionChanged` fires when a selection becomes or stops being non-empty; on a password field `InsertText` and `DeleteText` return false (`SetTextContents` works); selection is checked on `ValueChanged` too; Sentence is treated as line, and the start and end boundary variants give the same unit. Cost: a reviewer may disagree.
- T10-follow-up: `CopyText` answers an empty reply and `DeleteText` of an empty span posts nothing; four tests pin the T10 choices. Cost: one small commit.

Open (4f):
- Manual per-release checklists (Narrator, NVDA, VoiceOver, Orca): accessibility guide section 13. None has been run: the first pass is at the first release. Explicit checks: VoiceOver double speech while typing; VoiceOver's attributed-string and selected-text-ranges fallback; the first value change on first sighting (macOS and Windows); two attaches of one HWND; Narrator reading words across a newline. → open (first release)
- The macOS bridge, the Windows client test and MSVC were first compiled on CI; the Windows client test skips under Wine (`CreatePropertyCondition` is `E_NOTIMPL`) and a skipped case counts as passed (read its MESSAGE in CI logs). → note
- First value change on first sighting is silent on macOS and Windows (seed `textSeen`). VoiceOver may speak twice while typing (check by hand; `AXTextStateChangeType` in `userInfo`). `accessibilityAttributedStringForRange:` and the selected-text-ranges fallback need a hand check. → follow-up
- Two attaches subclassing one HWND leak the first reference; `WM_NCDESTROY` assumes a host-thread HWND (not asserted). `forgetGoneText` runs per event, not per flush. → follow-up
- macOS: an element's `accessibilityHitTest:` answers self for points outside its frame (AppKit's convention); no `NSAccessibilityPostNotification` seam for tests; a start inside a surrogate widens; getters are O(n) on big documents; the caret after a final newline lands on an empty line. → follow-up
- AT-SPI: bridge shutdown can wait up to 5 s if it lands during a blocking bus call (each connection's handshake and `Hello`, `AddMatch`, `GetAll`, `GetAddress`, `Embed`: each bounded at 5 s since the final review's M4, which replaced libdbus's 25 s `bus_register` and `bus_add_match`), and indefinitely on a peer that stops reading during flush. → follow-up (a pending-call reply needs `message_get_reply_serial` in the loader)
- AT-SPI: text tracking keeps a copy of each text node's text while a reader is on the bus, and an O(n) comparison per event on a large node (compare against the previous snapshot's `shared_ptr` instead). A first edit is silent when the tree was published before the bridge went on the bus, and after the reader turns back on. → follow-up
- AT-SPI: `ChildrenChanged` guesses the child (the last child, or the node); a flush after each wake is a blocking write; `Writer::end()` unbalanced leaves `ok()` true; the loader's function-pointer signatures are not checked against `<dbus/dbus.h>`; `answerPeer` sends no reply on an OOM building the GetMachineId reply. → follow-up
- Any AX client's first query turns the reader on (macOS, Windows and Linux). It stays until the VoiceOver flag goes true to false (macOS), `refresh()` finds `SPI_GETSCREENREADER` false with no UIA client listening (Windows), or `ScreenReaderEnabled` goes true to false (Linux). → note
- Text units: `\v`, `\f` and NBSP are not spaces; a text over 2 GB has unchecked casts. → follow-up
- Smaller: the `SnapshotOptions` comment names Windows before it existed; `windows()` order is `WindowId` order and undocumented in the header; the `Rig` default could be a named `androidOptions()`; `check_include_file_cxx` on imported targets fails safe on CMake versions that ignore it; test names containing `;` would break the test-environment include file (already rejected repo-wide); a ninja_log noise line in the libcxx build dir; on a real Windows runner with `SPI_GETSCREENREADER` set, the sdl3 App tree check skips. → follow-up
- No collection info on Linux or macOS (Ruling I5-doc): AT-SPI and NSAccessibility are not given a list's size, row and column counts, a row's or cell's position, or a tree item's level, so Orca and VoiceOver do not say "row 3 of 40" or "level 2". Windows has the counts and positions (UIA Grid and GridItem) but no level; Android has all. → follow-up (AT-SPI `Table`/`TableCell` and `GetAttributes` level, NSAccessibility rows, columns and disclosure level)
- Android and iOS are untouched by 4f. → note

## From Layer 4g

Done (packaging; guides `docs/guides/packaging.md` (new), `mobile.md` sections 2 and 15, `README.md`; plan `docs/superpowers/plans/2026-12-04-layer4g-packaging.md`):
- `widgetbox_icon` (`tools/icon`): the Android adaptive, iOS and desktop icon sets from one PNG or SVG; `wb::sdl3::setAppIcon` and the Windows icon resource.
- `wb_add_app` keywords `ICON`, `ICON_BACKGROUND`, `BUILD_NUMBER`, `ORIENTATIONS`, `PERMISSIONS`, `ANDROID_SOFT_INPUT`, `ANDROID_KEYSTORE`, `ANDROID_KEY_ALIAS`, `IOS_TEAM` and `IOS_PROFILE`.
- iOS: the app icon catalog, signing settings, and `<app>_xcarchive` and `<app>_ipa` (`tools/ios`).
- Android: a generated Gradle project per app and `<app>_apk_debug`, `<app>_apk` and `<app>_aab`; signing through the environment or a properties file (`tools/android`, `platform/android/template`).
- The repository's apps and the `android` CI job use the generated projects.
- CI: the `android-store` and `ios-store` jobs, and `nightly.yml`.

Rulings in force (4g):
- The generated Android project exists for a source build on a native host only; a `find_package` consumer has none (an Android build needs WidgetBox's sources).
- Without signing settings the store targets still build: Android release is debug-signed, iOS is unsigned.
- The nightly gate compares with the last completed nightly run, not the last successful one, so a failed nightly is not rerun on the same commit; dispatch it by hand to retry.
- The store artifacts CI uploads are signed with a 2-day throwaway key (Android) or unsigned (iOS), for inspection only.
- The Android string escape uses `\'` and `\"` (what aapt2 reads), not entities.

Open (4g), limits and follow-ups:
- No macOS `.app` bundle or `.icns` for desktop apps, and no Linux `.desktop` file. → follow-up
- The signed iOS path (team, profile, export) is not verified on CI, and no CI step reads the Apple secrets yet (`WB_IOS_TEAM`, `WB_IOS_PROFILE`, `WB_IOS_CERT_P12_BASE64`, `WB_IOS_CERT_PASSWORD`). → open (first Apple account)
- A permission reason cannot contain `;`, `[` or `]`. Permissions are not requested at run time by WidgetBox. → note
- The nested icon tool is not rebuilt when its sources change (delete `<build>/_wb_icon_host`); key it on a hash or version. → follow-up
- Raw Android permission names are not validated: one with a quote or `<` can break the manifest. Check `[A-Za-z0-9_.]+`. → follow-up
- The Android string escape does not handle `%` (aapt2 rejects non-positional substitutions in a name such as `100%`) or runs of whitespace. → follow-up
- Keystore and alias checks use truthiness (a value that CMake reads as false is ignored): test for a defined, non-empty value. There is no test of `wb_add_app`'s own argument parsing, and one fixture check of an empty `ORIENTATIONS` is brittle. → follow-up
- The corrupt-icon test passes without a decode attempt. `enable_language(RC)` runs on every Windows configure, with or without `ICON`. The generated `app_icon.rc` could use `file(CONFIGURE)`. → follow-up
- iOS: `IOS_PROFILE` is dropped silently when the generator has no Release configuration; `ICON` with a non-Xcode iOS generator is not rejected (it fails later); `WIDGETBOX_IOS_TEAM=OFF` counts as a team; no committed fixture tests the iOS configure logic. → follow-up
- Android: no fixture or CI job builds a real FetchContent consumer. The generated project's native configure gets `-DFETCHCONTENT_SOURCE_DIR_<NAME>` automatically for FetchContent's default layout (a script-mode test covers the derivation), but the end-to-end path (a `FetchContent_Declare` consumer built into an APK by Gradle, with no second clone) is untested; add a fixture that declares WidgetBox from a local `file://` or `SOURCE_DIR` and builds its `_apk_debug` in `android-store`. → follow-up
- Android: `fetch_sdl.cmake` has no lock, so two Gradle builds that fetch SDL for the first time at once (Makefiles or Visual Studio, which do not serialise the targets) race on `wb-android/_sdl`; every native argument is escaped as a path (a backslash becomes `/`), user arguments included; `WIDGETBOX_ANDROID_CMAKE_ARGS` keeps the first configure's `WIDGETBOX_BUILD_MOBILE_SMOKE`; a missing signing properties file also fails a debug build; the generated project has no test with an `ASSETS` directory that has a space; the manifest template repeats the legacy project's manifest. → follow-up
- The Android smoke runs `resolve-activity` with a bare package (add the MAIN action and LAUNCHER category to be deterministic) and calls `adb` twice for logging; `run.cmake` lists the app set in two places. → follow-up
- CI: `android` and `android-store` share one Gradle cache key, so parallel runs warn on save (the key does hash `platform/android/template/**`; the remaining point is the key shared by the two jobs); the 2-day throwaway key is shorter than the 7-day artifact retention (it is commented); the workflow lint does not cover `nightly.yml`'s job list; the Gradle cache is not searched for a signing password. → follow-up
- `windowSoftInputMode` and the nightly schedule are closed above (done in 4g).

## From Layer 4h

Done (examples and guides; plan `docs/superpowers/plans/`, Layer 4h):
- `wb_add_app` `DESKTOP_ONLY`: a desktop app in a tree with phone apps (no Gradle project or store targets on a host build).
- Icons for `widgetbox_game_ui` and `widgetbox_editor_shell`; the editor shell is `DESKTOP_ONLY` with a bundle id and display name.
- The nightly `android-store` and `ios-store` jobs package and check the hello world and the game UI (`ASSET=` in `check_package.cmake` and `check_archive.cmake`).
- Guides: packaging "The examples", README, and cross-links between the four Layer 4 guides and `packaging.md`.

Rulings in force (4h):
- The editor shell is desktop-only (user, 2026-12-05); the spec's store targets for examples are met by the hello world and the game UI.
- `DESKTOP_ONLY` in an Android or iOS build is a FATAL_ERROR, not a silent skip; a project guards the call on phones.
- The consumer fixture guards its `DESKTOP_ONLY` app on Android and iOS.

Open (4h):
- The iOS store run of the game UI is verified only by CI (macOS). → open
- `check_package.cmake` tests `if(ASSET)` where `check_archive.cmake` tests `DEFINED`. → minor
- `check_archive.cmake`'s `ASSET` `EXISTS` check also accepts a directory. → minor
- The `DESKTOP_ONLY` iOS error branch has no test. → follow-up

## Layer 4 closed

Layer 4 (mobile polish and accessibility) is complete as of 2026-12-05: gestures (4a), long press and touch selection (4b), keyboard, safe areas and system settings (4c), haptics, idle, memory and phone files (4d), phone screen readers (4e), desktop accessibility (4f), packaging (4g) and examples and guides (4h); each stage's items are in its "From Layer 4x" section above.
