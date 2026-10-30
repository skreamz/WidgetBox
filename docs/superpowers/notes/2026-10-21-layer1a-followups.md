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
  - Theme assets packaged into the APK or app bundle (`wb_add_app ASSETS`). → Layer 4 store packaging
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
| Touch long-press context menus (2a-2 out of scope) | Layer 4 |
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
- Touch double-tap counting is keyed by pointer type, not finger id, so two fingers landing near-simultaneously within 16 units and the interval count as a double tap. Rare. → revisit with Layer 4 multi-touch gestures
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
- Touch never selects in TextEdit (a pan scrolls, a tap places the caret), as in TextField: a read-only log on a phone cannot be selected or copied by touch. → Layer 4 (long-press selection with handles, for TextField and TextEdit together)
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
- A touch tap on the line numbers emits `gutterPressed` without selecting (2e-1's "touch never selects"; Layer 4 with long-press selection). The `gutter` part's padding pads only the line-numbers column (2e-2 Task 3, accepted).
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
- A hover card closes `kHoverSeconds + kHoverCloseSeconds` after the hover ends while the pointer stays over the text, because TextEdit reports no pointer positions between rests (2f-1 Task 10 review, queued): a core hook for pointer moves over the text, or a pointer-position query, would let it close as soon as the pointer leaves `HoverInfo::range`. Open: queued for the 2f-1 final wave (a core TextEdit addition).
- A document replacement noticed during a change runs `CodeEditor`'s reopen (services closed and opened, `diagnosticsChanged`) inside `TextDocument::changed` (2f-1 Task 10 review, queued); posting it after the edit call, as the stale callbacks are, would let its handlers edit. Open: queued for the 2f-1 final wave.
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

Out of scope, recorded by the plan: the LSP client and everything over JSON-RPC (2f-2); semantic tokens, server folding ranges, code actions and quick fixes, rename, references, document symbols, inlay hints and code lens (the hooks exist: a higher-priority span layer, `setFoldRegions`; a later stage or the host); a user snippet library (a host service returns snippet items); per-language formatters (design "no built-in formatter"); highlighting inside hover code blocks beyond a single-language Label; Unicode identifier classes beyond "every byte from 0x80 is an identifier byte"; Apple-native text keys (core text follow-ups).
