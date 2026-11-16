# WidgetBox Layer 3d: Full Skinning (image parts for every widget, per-state skins and tints, per-widget skins in code, animated skins, and host-resolved texture names, on both renderers) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Every part of every widget can be drawn from an image, including the parts drawn as shapes today (checkbox tick, radio dot, slider track and fill, progress fill, scrollbar track and thumb, dropdown arrow, focus ring). Skins change per state, each state with its own tint, and cross-fade over the state transition. A skin set on one widget in code wins over the theme. Skins animate from sprite sheets at a frame rate, looping or once. Theme files name textures that the host's asset system resolves (by name, or to an engine `VkImage` or SDL texture by handle), with hot reload and diagnostics. It all renders identically on `wb::sdl3` and `wb::vulkan`, crisp at every scale, on desktop and mobile (design §2 goal 3, §6 "3d").

**Architecture:**
- **Skins are style values.** `NineSlice` grows a texture name, a density and sprite-sheet frames. `Style` grows a `mark` image (the part's shape-drawn glyph), tints, a filter, a fit and a focus-ring skin. Theme rules reach parts through the existing `Type::part:state` selectors.
  - Code skins (`Widget::setSkin(part, states, PartSkin)`) apply after the theme's rules, inside style resolution. So per-state transitions, hot reload and code overrides share one path.
- **Three paint helpers, used by every widget.** `detail::paintSkinOrFill`, `detail::paintMark` and `detail::PartEffects` (core, GPU-free) replace the widgets' direct shape calls. The shapes stay as the fallback when no image is set, so an unskinned widget paints exactly as today.
- **Names resolve outside paint.** The Context interns texture names and calls the host's `TextureResolver` only in `update()`, at theme parse and on refresh, never during paint or render. Paint does an O(1) lookup. Draw data carries only `TextureId`s, so render threads and both renderers never see names.
- **The renderers gain two things:**
  - a nearest-filter sampler, selected per draw command (`DrawCmd::filter`);
  - per-texture generations replacing 3c's single global generation (the 3c R26 follow-up), because 3d makes per-frame external rebinding and skin uploads common.
  - No new shader stage.

**Tech Stack:** As 3c: the C++26 common subset, CMake 4.4, Ninja, doctest 2.4.12, Vulkan-Headers `vulkan-sdk-1.4.363.0`, Vulkan 1.1 floor, SDL 3.4.18, the pinned `tools/compile_shaders.cmake` tools (unchanged: no new stage), lavapipe and the validation layer in CI, and NDK r30. Compilers: GCC 16.2, Clang 23, AppleClang and MSVC (CI).

**Spec:** `docs/superpowers/specs/2026-10-31-layer3-game-kit-design.md`. This plan implements these sections:
- §2 goal 3 in full;
- §2 goal 4's custom shader attached to "a skin" (a skinned part's effects; Decisions "Skin parts carry effects");
- §2 goal 5's "engine `VkImage`s can be used as textures and skins by handle";
- §2 goal 1's "never looks soft" for images (density, image sets, SVG at scale, the inset rule) and "Only what changed is rebuilt" (skins never relayout);
- §2 goal 2's "style values" (skin tint and frame are animatable);
- §4 "Skinning needs a custom widget subclass …", "Effects or skins work only on one renderer or only on desktop", and "hitches (allocation spikes …)";
- §5 (core GPU-free; bounds counted; injectable clock);
- §6 "3d" and "Parity and crispness tolerance";
- §7 Layer 1 theming (nine-slice skins with regions, theme files with hot reload, `ImageAsset` decoding), which this extends;
- §8 zero steady-state allocation, nothing created mid-frame, renderer parity, scales 1x to 3x, and the three checkers.

**Depends on** 3c, merged to `main` (93d5eb8).

## Global Constraints

- **Inherited from 3c's Global Constraints** (verbatim in intent):
  - the C++26 subset;
  - the library bans: `std::filesystem`, `std::format`, `std::regex`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `std::expected`, `std::span::at`, and any C++23 library feature missing from the NDK's or Apple's libc++;
  - MIT; ASCII-only public headers; `-Werror`;
  - doctest test names contain no `;`; no enumerator is named `None`;
  - every new target calls `wb_set_warnings`;
  - module boundaries: core stays GPU-free; SDL and Vulkan code stay in their modules;
  - the Vulkan loader rule; validation is an assertion in every `vkgpu:` case, with `WB_REQUIRE_VALIDATION=1` in the lavapipe job;
  - bounds are counted, never wall-clock. Skin time comes from `Context::time()`, which tests inject through `update(dt)`.
- **Android:** Android testing runs only through `cmake -DJOB=android -P tools/ci/run.cmake` on the isolated test emulator; never a bare adb; never touch emulator-5554, emulator-5556 or device 3B15AB00E3K00000. Never push.
- **MSVC is CI-only. Use these local proxies:**
  - GCC builds with `-Wshadow`, and every task must be clean under it.
  - No local may be named after a member, whether inherited or of an enclosing class. Never name a local `focused`, `blurred`, `destroyed` or `scrolled` inside `Widget` subclasses, their nested `Impl`s, or the paint helpers.
  - A public float field that takes literals is `wb::OptionalFloat` or a plain `float`, never `std::optional<float>`.
  - No implicit narrowing. `static_cast` where float meets int and where 64 bits meet 32 bits (MSVC C4244/C4267). This applies to frame indices, region arithmetic and texture sizes.
  - A test target that calls `std::getenv` or `fopen` gets `_CRT_SECURE_NO_WARNINGS` under MSVC.
- **Theme numbers are parsed through float.** Every 3d integer is bounded well below 2^24, so none needs token-text parsing:
  - frame counts and columns at most 1024;
  - gaps at most 4096;
  - regions at most 16384.
  - A fractional value where an integer is expected is the Error `expected an integer`.
- **Held values.** An animated skin value (`SkinTint`, `SkinFrame`) follows 3c ruling R23:
  - It replaces its field (absolute).
  - A held value outlives the skin it was written on and applies again when a skin is set again.
  - `clearAnimatedStyle()` drops it.
  - Decisions "Animatable skin values" pins the rest.
- **Nothing is created mid-frame.** No pipeline, sampler, shader module, descriptor set layout or texture is created inside a frame. The nearest sampler is created with the linear one. Texture creation happens only in host calls, in the resolver (inside `update()`), and in theme parses. `Stats::pipelinesCreated` and a new `Stats::samplersCreated` prove it on both renderers.
- **Zero allocation per steady-state frame** for the skin paths: paint (including cross-fades and flipbooks), name lookups, the skin tick, plan, render, prepare and draw. The allocation counter proves it with 3a's convention. Only growth may allocate (a new name, a new code skin, a first part layer).
- **Parity.** Skins are content. Both renderers match within 1 per channel per pixel (spec §6). Opaque art drawn at its own density is texel-exact.
- **No global invalidation counter.** Cached-layer invalidation follows the textures a layer actually samples (Decisions "Per-texture generations"). Nothing new in 3d keys a cache on one context-wide counter.
- **Builds and verification** (3b and 3c rules):
  - Each verification step first confirms that `cmake --build <dir>` exited 0. A failed build leaves ctest running stale binaries, which pass falsely.
  - Use `--no-tests=error`.
  - Send sanitizer and GPU output to a log. Check `echo $?` and `grep -c "runtime error"`, and for TSan `grep -c "WARNING: ThreadSanitizer"`.
  - Local jobs: `cmake -DJOB=<default|shaders|nocode|tsan|libcxx|lavapipe|android> -P tools/ci/run.cmake`.
  - The `lavapipe` job runs here with `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/radeon_icd.json` (RADV).
  - Report a step that was not run as **not run**.
  - Never build into an existing `build-*` directory a job does not own.

## Review Focus

1. **Textures that go away or change under a skin.**
   - Cases:
     - the host destroys a texture a name is bound to;
     - the resolver returns a different handle on refresh;
     - device loss with externals bound by name;
     - a code skin's raw `TextureId` is destroyed;
     - a ThemeFile reload between `prepareFrame` and `render`.
   - Expected:
     - a destroyed bound id sends its names back to pending, and they resolve again before the next paint;
     - a new handle shows on the next frame, without relayout;
     - `resume()` after `deviceLost()` resolves every name again;
     - a raw destroyed id draws nothing, because `planDraws` skips unknown ids;
     - the prepared frame draws its old ids, which stay alive until the next `update()` (ThemeFile's retire rule).
   - Tests:
     - Task 3: "destroying a bound texture re-resolves its names in the next update", "refreshTextureName asks again and a new handle repaints without relayout", "resume after deviceLost re-resolves every name and a plain resume does not";
     - Task 4: "a destroyed skin texture draws nothing";
     - Task 8: "a reload between prepareFrame and render draws the prepared frame and destroys nothing it uses";
     - Task 10: "a skin bound to an external survives device loss through the resolver".
2. **Hostile skin geometry.**
   - Cases:
     - a region outside the texture;
     - slices larger than the region;
     - a destination smaller than its corners;
     - density 0, negative, NaN or 1e9;
     - 0 or 100 000 frames;
     - columns above the count;
     - a sheet whose rows run past the texture;
     - a gap of 1e6;
     - a resolver reporting size 0.
   - Expected: `detail::sanitize(NineSlice&)` clamps everything per Decisions "Public types". The Painter shrinks corners proportionally and emits no inverted quad. Nothing reads outside the texture, and nothing crashes.
   - Tests:
     - Task 1: "skin values are sanitised";
     - Task 2: "a destination smaller than its corners shrinks them and emits no inverted quad";
     - Task 3: "a resolver result with an invalid id or empty size counts as unresolved".
3. **Softness and bleeding at fractional scales.**
   - Cases:
     - an atlas entry with opaque neighbours drawn at 0.75x, 1.5x, 2x and 3x;
     - a skin under a rotation;
     - nearest filtering at 1.5x;
     - a 1x PNG on a 2x window;
     - an SVG skin after the window moves to a 2x monitor.
   - Expected:
     - no neighbour texel reaches the screen (the inset rule);
     - art at its own density is texel-exact;
     - SVGs re-rasterise at the new largest scale;
     - `image-set` picks the right variant.
   - Tests:
     - Task 2: "a scaled cell inside an atlas is inset by half a texel and a 1:1 cell is exact", "a rotated nine-slice insets every edge inside the texture";
     - Task 8: "SVG skins rasterise at the largest window scale and re-rasterise when it changes", "image-set picks the smallest density at or above the scale, else the largest";
     - Task 10: "an atlas neighbour never bleeds into a scaled skin", "a skin at its own density is texel-exact".
4. **Flipbook clocks under odd time.**
   - Cases:
     - a 10-second `dt` spike;
     - re-entering the state of a finished one-shot;
     - the Animator's time scale at 0 (a paused game);
     - a held `SkinFrame`;
     - a flipbook scrolled out and back;
     - a flipbook inside a cached 3c layer;
     - an hour-long session.
   - Expected:
     - the frame is computed from elapsed time, never accumulated, in `double`;
     - one redraw per visible frame change, and none while culled or finished;
     - re-entering the state restarts a one-shot;
     - skins keep animating when the time scale is 0;
     - a held frame stops the clock's redraws;
     - a cached layer re-renders only on a frame change.
   - Tests:
     - Task 5: "a 10-second dt jump lands on the right frame and requests one redraw", "re-entering the pressed state restarts a one-shot", "Animator time scale 0 does not pause skins", "a SkinFrame value stops the clock-driven redraws", "a flipbook scrolled out of view stops requesting redraws and restarts when painted again", "a flipbook inside an isolate layer changes the layer's content hash only on frame changes".
5. **Precedence and transitions across code, theme and states.**
   - Cases:
     - a code skin for a state never entered;
     - a theme hot reload while code skins are set;
     - a transition from a code skin to a theme skin;
     - a code `clearSkin` over a theme skin;
     - the new `track` parts appended to existing part lists;
     - a cross-fade from an image to the plain fill.
   - Expected:
     - code entries apply after every theme rule, ordered among themselves by state specificity;
     - a reload keeps them on top;
     - transitions cross-fade per Decisions "Per-state skins and transitions";
     - appending `track` shifts no existing part index.
   - Tests:
     - Task 4: "a per-state code skin applies only in its state in specificity order", "a theme hot reload keeps code skins on top", "a skin to plain fill transition draws the fill over the old skin";
     - Task 6: "appending track keeps every existing part index".

---

## Decisions

- **Staging and scope.** 11 tasks. No new module.
  - Public types go in `include/widgetbox/skin.hpp` (in the umbrella; `NineSlice` moves there from `theme.hpp`, which includes it).
  - The paint helpers go in `src/core/skin_paint.hpp/.cpp` (internal).
  - The renderers extend in place.
  - Not in 3d (each recorded as a follow-up in Task 11):
    - flipbooks made of separate files, packed by ThemeFile (a sprite sheet covers them);
    - tiled nine-slice edges;
    - mipmaps (the `image-set` and SVG-at-scale rules cover minification);
    - a ThemeFile atlas of all theme images (it would reduce texture switches);
    - a separate radio mark for `MenuItem::check`;
    - packaging theme assets into the APK or bundle (Layer 4);
    - custom vertex shaders (3c follow-up).
- **Part naming.** The stable names are the existing `Widget::styleParts()` names, the same strings used by theme selectors (`Slider::thumb:hover`) and by code (`setSkin("thumb", Hovered, …)`). `""` is the widget itself.
  - 3d adds one part, `track`, appended to the parts of `ScrollArea`, `TextEdit`, `ItemView` (`ListView`, `TreeView`, `TableBody`) and `GridView`. The built-in rules leave it transparent.
  - A shape-drawn glyph is not a new part. It is the **mark** of its part (`Style::mark`), so `Checkbox::indicator { skin: …; mark: … }` covers the box and the tick.
  - Internally a part is a `detail::PartSlot` (`std::uint8_t`): 0 is the widget, and `i + 1` is `styleParts()[i]`.
- **Public types** (`skin.hpp`, namespace `wb`; aggregates with member initialisers; `operator==` defaulted):
  - `enum class TextureName : std::uint32_t { Invalid = 0 };` A name interned by one Context, meaningless in another.
  - `struct TextureRef { TextureId texture{TextureId::Invalid}; Size textureSize{}; Rect region{}; float density = 1; };` This is what a name resolves to. An empty `region` means the whole texture.
  - `using TextureResolver = std::function<std::optional<TextureRef>(std::string_view name)>;`
  - `enum class TextureFilter : std::uint8_t { Linear, Nearest };` lives in `texture_id.hpp`, so `draw.hpp` can use it.
  - `struct SkinFrames { std::uint16_t count = 1, columns = 0, gap = 0; float fps = 12; bool loop = true; };`
    - Frame `i` is the region moved by `(i % columns) * (region.w + gap)` and `(i / columns) * (region.h + gap)`. `columns == 0` means one row.
  - `enum class SkinFit : std::uint8_t { Stretch, Reveal };`
  - `struct NineSlice { TextureId texture{TextureId::Invalid}; Insets slice{}; Size textureSize{}; Rect region{}; TextureName name{TextureName::Invalid}; float density = 1; SkinFrames frames{}; };`
    - The first four fields keep their meaning and order, so existing aggregate code compiles unchanged.
    - `slice` and `region` are in texture pixels.
    - `density` is texture pixels per layout unit, so corners measure `slice / density` layout units.
    - A set `name` wins over `texture`. `textureSize` and the base region then come from the `TextureRef`, `region` (if set) is relative to the resolved region's origin, and the density multiplies the resolved one.
  - `struct PartSkin { std::optional<NineSlice> skin{}, mark{}, focusRingSkin{}; bool clearSkin = false, clearMark = false, clearFocusRingSkin = false; std::optional<Color> skinTint{}, markTint{}; std::optional<TextureFilter> imageFilter{}; std::optional<SkinFit> skinFit{}; std::optional<Effects> effects{}; };`
  - `namespace detail`:
    - `void sanitize(NineSlice&);`
      - density: non-finite or `<= 0` gives 1, capped at 16;
      - count: clamped to `[1, 1024]`;
      - columns: 0 or above the count gives the count;
      - gap: capped at 4096;
      - fps: non-finite or `<= 0` gives 12, capped at 240;
      - region: clamped to the texture (empty after clamping means the whole texture);
      - frames: the count is cut to the frames whose rects fit inside the texture (at least 1);
      - slices: negatives give 0, and each pair is scaled down to fit the region.
    - `struct SkinFrameAt { std::uint16_t index = 0; double nextIn = std::numeric_limits<double>::infinity(); };` and `SkinFrameAt skinFrame(const SkinFrames&, double elapsed);`
      - The index is `floor(elapsed * fps)`. It wraps when looping and holds the last frame otherwise.
      - `nextIn` is the time to the next change: infinite for one frame or a finished one-shot.
      - Negative or NaN `elapsed` counts as 0.
    - `Rect frameRegion(const NineSlice&, std::uint16_t index);` gives the frame's rect in texture pixels.
- **Style and StylePatch.**
  - `Style` gains:
    - `std::optional<NineSlice> mark{}`, `focusRingSkin{}`;
    - `Color skinTint{255, 255, 255, 255}, markTint{255, 255, 255, 255}`;
    - `TextureFilter imageFilter = TextureFilter::Linear`;
    - `SkinFit skinFit = SkinFit::Stretch`;
    - the cross-fade state, written only by `lerp`: `std::optional<NineSlice> skinFrom{}, markFrom{}; float skinMix = 1, markMix = 1;`
  - Tints, filter and fit are style fields, not image fields, so they cascade independently of which rule set the image. A `:hover { skin-tint }` rule survives a more specific rule that swaps the image.
  - `StylePatch` gains `std::optional<NineSlice> mark{}, focusRingSkin{}; bool clearMark = false, clearFocusRingSkin = false; std::optional<Color> skinTint{}, markTint{}; std::optional<TextureFilter> imageFilter{}; std::optional<SkinFit> skinFit{};`. The clears win over a value in the same patch, as `clearSkin` does.
  - The tint multiplies the image's texels (it is the vertex colour), in straight alpha.
- **Per-state skins and transitions.** `lerp(Style a, Style b, t)`:
  - Equal images (`==`) keep the image, and the tints lerp as colours.
  - Different images (including image to none, or none to image) set `skin = b.skin`, `skinFrom = a.skin` and `skinMix = t`. At `t >= 1`, `skinFrom` is cleared and `skinMix` is 1. Marks follow the same rule.
  - `imageFilter`, `skinFit` and `focusRingSkin` snap at 0.5.
  - The painter draws a mix below 1 as the **old look at full opacity, then the new look over it at opacity `skinMix`**:
    - The old look is `skinFrom`, or the fill when there is none. The new look is `skin`, or the fill.
    - This is exact for opaque art. Translucent areas of the new skin show the old one until the end, and `skinning.md` documents that.
  - The outgoing image holds the frame it showed when the transition began.
- **Code skins** (the 3c `setEffects` pattern, keyed by part and state):
  - `Widget& setSkin(std::string_view part, std::uint8_t states, std::optional<PartSkin> s);` sets or, with `nullopt`, removes the entry for (part, states).
  - `Widget& setSkin(std::optional<PartSkin> s);` is `setSkin("", 0, s)`.
  - `Widget& clearSkins();`
  - Entries apply after every theme rule. They match when `(state & states) == states`, ordered by `popcount(states)` with ties in first-set order. Each applies as a `StylePatch` built from its fields, including `effects`, which sets the part's whole `Style::effects`.
  - An unknown part is ignored.
  - A change re-resolves the affected styles without animating (like a theme change), repaints, and never relayouts.
  - Entries live in `WidgetVisual::skins`, a vector that allocates on set only.
- **Paint helpers** (`skin_paint.hpp`, namespace `wb::detail`, called by every widget):
  - `bool paintSkinOrFill(Painter& p, const Widget& w, PartSlot slot, Rect box, const Style& s, float radius, Rect span = {});`
    - It draws the skin (with the cross-fade), or else `fillRoundedRect(box or span, radius, s.background)`. It returns whether it drew.
    - A non-empty `span` is a fill's extent. `Stretch` lays the skin over `span`. `Reveal` lays it over `box` and clips to `span` (a pushClip).
    - Shadows and borders stay with their callers.
  - `template <class Shape> void paintMark(Painter& p, const Widget& w, PartSlot slot, Rect markBox, const Style& s, Shape&& shape);` draws `s.mark` stretched over `markBox` in `markTint`, or else calls `shape()`. It cross-fades by the same rule.
  - `Rect markBox(Rect shapeBounds);` gives the smallest square holding the shape's bounds, with the same centre.
  - `void paintFocusRing(Painter& p, const Widget& w, PartSlot slot, Rect bounds, float radius, const Style& s);` draws `s.focusRingSkin` as a nine-slice over `bounds` outset by `offset + width`, or else today's stroke. Every ring site uses it.
  - `class PartEffects` (RAII, non-copyable). Its constructor is `PartEffects(Painter&, const Widget&, PartSlot, Rect box, const Style&)`. Around a part's drawing, it calls `backdrop` and `beginLayer`/`endLayer` with key `partLayerKey(w.serial(), slot)`, when the part style's effects need them. The key is `(std::uint64_t{slot} << 56) | serial`.
  - Images resolve here: a set `name` is looked up through `w.context()->lookupTexture`. An unresolved name draws nothing, not the fallback, so a missing asset is visible as missing.
  - The frame comes from the part's clock (Decisions "Animated skins").
  - The Painter call is `nineSlice(dst, NineSliceDraw{…, s.imageFilter})`.
- **Parts catalogue** (`docs/guides/skinning.md` holds the full table; the Task 6 and Task 7 tests hold it as data). Each part's rects:
  - **Game-facing widgets (Task 6):**
    - `""` of every widget: the bounds. `Widget::paint` already reads `skin`, and now goes through `paintSkinOrFill` and `paintFocusRing`.
    - `Checkbox::indicator`: box and mark over the 16-unit indicator box (the tick).
    - `Checkbox::mixed`: box and mark over the indicator box (the dash).
    - `Radio::indicator`: box and mark over the indicator box (the dot).
    - `Slider::track`: box. `Slider::fill`: box with span. `Slider::thumb`: box.
    - `ProgressBar` `""` is the track. `ProgressBar::fill`: box = content, span = the value, or the indeterminate segment.
    - `ScrollArea::thumb`: box. `ScrollArea::track` (new): box = `Bar::track`, drawn only while the bar shows.
    - `Dropdown::arrow`, `ComboBox::arrow`: mark over `markBox(chevron)`.
    - `TextField`, `NumberField`, `ComboBox` `selection`: a box per selection rect. `NumberField::fill`: box with span.
    - `ValueBar` `""`: the track. `ValueBar::fill`, `lag`, `gain`: box = bar, span = each extent.
    - `MenuItem::check`, `arrow`: marks.
    - `TabBar::tab`, `indicator`, `insert`: boxes. `TabBar::close`: box and mark. `TabBar::overflow`: mark.
    - `ToolbarOverflow` `""`: mark (the chevron).
    - `Toast::accent`: box. `Toast::close`: mark.
    - `Dialog::card`: box. `Dialog::grip`: mark.
    - `Splitter::handle`: box, plus a mark over the centred line's own rect (not squared).
    - `Image` `""`: draws its texture with `style().imageFilter`.
  - **Editor widgets (Task 7):**
    - `ItemView::thumb`, `track` (new), `dropIndicator`: boxes. `TreeRow::branch`: mark.
    - `TableHeader::section`: box. `TableHeader::sortArrow`: mark.
    - `GridView::thumb`, `track` (new), `marquee`, `dropIndicator`: boxes.
    - `PropertyRow::arrow`, `grip`: marks. `PropertyRow::insert`: box. `PropertyCategory::arrow`: mark.
    - `ColorPicker::preview`, `checker`; `ColorStrip::thumb`, `checker`; `ColorButton::swatch`, `checker`: boxes. The colour is still drawn over a preview or swatch skin, inset by the part's padding.
    - `ColorArea::marker`: mark.
    - `DockDropOverlay::preview`: box. `marker` and `markerHot`: box and mark.
    - `TextEdit::thumb`, `track` (new), `selection`, `current-line`, `find-match`, `find-current`, `gutter`, `fold`: boxes. `TextEdit::fold-marker`: mark.
    - The row, cell and tab focus rings go through `paintFocusRing`.
  - **Text parts** draw only text, so they take no image: `placeholder`, `prefix`, `shortcut`, `title`, `line-number`, `line-number-current`, `empty`.
- **Skin parts carry effects** (closing the 3c follow-up "Effects on individual skin parts").
  - A part's resolved `Style::effects` (from theme part rules, or `PartSkin::effects`) apply to that part's drawing through `PartEffects`, using 3c's layers, so a custom shader attaches to a skin as spec §2 goal 4 asks. `Slider::thumb { glow: …; shader: wobble }` works.
  - Justification: no new mechanism; the layer, cache and degrade rules all hold.
  - `Widget::inkBounds()` grows by the largest reach among the parts' effects. This is conservative: the parts' rects are not known there.
  - A part's time-driven effects tick the widget like its own.
  - Part effects are not animatable by tracks (tracks target widgets). State transitions lerp them.
- **Animated skins.**
  - **Frame clocks.** Each style track keeps the `Context::time()` at which its `skin`, `mark` and `focusRingSkin` became the resolved image: a state change, `setSkin`, a theme change or the first resolve. These are private fields in `Widget::StyleTrack`.
    - The same image across a state change keeps its clock. A changed image, including changed frames, restarts it, so re-entering a state restarts a one-shot.
  - Skins run on the frame clock `Context::time()`, not the Animator's scaled time. A paused game (time scale 0) still animates its menus.
  - **Redraw only on frame changes.**
    - `paintTree` sets `WidgetVisual::skinNextFrame = +inf` before painting a widget. The helpers lower it to the `time()` of the next change of anything they drew.
    - A finite value starts 3c's visual tick (`startEffectTick`).
    - Each Animator step requests a redraw only when the effects are time-driven or `time() >= skinNextFrame`.
    - The tick ends when the widget's window painted a frame without painting the widget. `Window::paintCount()` is a new read-only per-window counter, and `WidgetVisual::paintedAt` is compared against it. It also ends when no image animates any more.
    - `Context::timeUntilNextTimer()` includes the earliest `skinNextFrame - time()`, so an idle editor sleeps until the next frame change.
- **Animatable skin values.**
  - `AnimProperty` gains `SkinTint = 21` (the widget's own `skinTint`, through the key's `color`) and `SkinFrame = 22`. Both are added to `kOwnedPropertyList`.
  - Theme keyframe names are `skin-tint` and `skin-frame`. The builder gains `.skinTint(Color from, Color to)` and `.skinFrame(float from, float to)`.
  - `SkinFrame` is floored and clamped to `[0, count - 1]`. While a value is held, it replaces the clock's frame, and the widget requests no clock redraws for its skin. That lets a HUD scrub a sheet by value.
  - Held semantics: per Global Constraints "Held values".
- **Texture names and the resolver** (`Context`, UI thread only):
  - `void setTextureResolver(TextureResolver r);` marks every name pending.
  - `TextureName textureName(std::string_view name);` interns without resolving. A new name is pending. Empty gives `Invalid`.
  - `std::pair<TextureName, bool> resolveTextureName(std::string_view name);` interns and calls the resolver now. It returns whether the name resolved. ThemeFile calls this once per name per parse, so a reload asks the engine again.
  - `void refreshTextureNames();` and `void refreshTextureName(std::string_view name);` mark names pending.
  - `const TextureRef* lookupTexture(TextureName) const;` returns null unless resolved (O(1), an index). `std::string_view textureNameText(TextureName) const;`
  - `Signal<std::string_view> textureNameUnresolved;` is emitted once per failed resolution inside `update()`.
  - **When the resolver is called:**
    - in `update()`, after timers and posted jobs and before styles, for each pending name;
    - in `resolveTextureName`.
    - Never during paint, layout, `render()` or `prepareFrame()`, and never on another thread.
  - A changed result requests a redraw and never a relayout (skins never change layout).
  - The result is sanitised. An invalid id or a non-positive size counts as unresolved. The region is clamped to the texture. A density that is not a positive finite number becomes 1.
  - **Lifetime:**
    - The Context keeps the resolver until replaced or destroyed. Its captures must outlive that, or the host calls `setTextureResolver({})` first.
    - Results are host-owned, and the Context never destroys them.
    - `destroyTexture(id)` makes every name bound to `id` pending.
    - `resume()` after `deviceLost()` makes every name pending, because hosts re-register externals under new ids.
  - **Re-entrancy and throws:**
    - The resolver may create or destroy textures and register externals.
    - It must not call `update()` or destroy the Context. A re-entrant `setTextureResolver`, `resolveTextureName` or `refresh*` from inside it does nothing.
    - A throw propagates from `update()`. That name stays unresolved until a refresh, and the other pending names resolve in the next update.
    - Inside a ThemeFile parse, a throw is the Error `texture resolver threw: <what()>`.
- **Theme files** (`theme_parse.cpp`; every property also takes `none`):
  - `<image>` is one of:
    - `image("path"[, x, y, w, h][, <d>x])`;
    - `image-set(image(…, <d>x), image(…, <d>x), …)`;
    - `texture("name"[, x, y, w, h][, <d>x])`;
    - `frames(<image>, <count>, <fps>[, <columns>[, <gap>]][, loop|once])`.
  - The lexer accepts the unit `x` on a number (a density). Anywhere else, a density is the Error `a density (2x) is only allowed in image(), texture() and image-set()`.
  - `skin`, `mark` and `focus-ring-skin` take `<image>` or `nine-slice(<image>, <slices>)`, where slices are in layout units and are multiplied by the density into texture pixels. A bare `<image>` is a nine-slice with no slices.
  - `skin-tint: <color>`, `mark-tint: <color>`, `skin-fit: stretch | reveal`, `image-rendering: smooth | pixelated`.
  - `texture()` goes through the new `ThemeParseOptions::resolveTextureName` (`std::function<std::pair<TextureName, bool>(std::string_view)>`).
    - Unset, it is the Error `texture() needs a texture resolver (none was given)`.
    - An unresolved name is the Warning `unknown texture '<name>'`, and **the skin is kept**: it draws nothing until a refresh resolves it, so assets streamed in later appear without a theme reload. This deliberately differs from 3c's shaders (R25: parse-time-only resolution needed a reload).
  - `image-set` picks the smallest density at or above the new `ThemeParseOptions::imageScale` (float, default 1), or else the largest.
  - `ResolvedImage` gains `float density = 1`.
  - `nine-slice`, `image`, `image-set`, `texture` and `frames` in any other property are the Error `<name>() is only allowed in skin, mark and focus-ring-skin values`.
- **ThemeFile density and SVG at scale.**
  - ThemeFile parses with `imageScale = ctx.largestWindowScale()`. That is new: the largest `dpiScale * userScale` over the windows, or 1 without windows.
  - It rasterises SVG images at that scale, with `density = imageScale`, replacing today's 1 px per layout unit.
  - `Context::windowScalesChanged` (new `Signal<>`) is emitted in `update()`, before styles, when `largestWindowScale()` differs from its value at the last emission.
  - On it, a ThemeFile whose last parse used an SVG or an `image-set` parses again, as a reload with the usual retire rule and `reloaded` emitted. So the same update paints crisp.
- **Crispness.**
  - Nine-slice grid lines snap to whole pixels (unchanged). Corners measure `slice / density` layout units.
  - **The inset rule** replaces `painter.hpp`'s "no half-texel inset":
    - A cell edge on the region's outer border that lies inside the texture (an atlas or sheet neighbour) is inset by half a texel when that cell is scaled.
    - "Scaled" means the cell's snapped pixel extent on that axis differs from its texel extent, or a residual other than a pure translation is pushed.
    - Edges on the texture's own border are never inset (clamp-to-edge already holds).
    - A 1:1 cell keeps exact uvs.
    - With bilinear filtering, no sample's footprint leaves the region at any magnification, or at minification up to 2x.
  - `image-rendering: pixelated` selects nearest sampling. It is texel-sharp at integer scales and gives uneven texel widths at fractional ones (documented). Linear stays the default.
  - Texel-exactness at a matching density is the crispness proof (Task 10).
- **Draw data and renderers.**
  - `DrawCmd` gains `TextureFilter filter = TextureFilter::Linear;`. `Painter::ensureCmd` breaks commands on it, `PlannedDraw` carries it, and `planDraws` never merges across it.
  - Painter:
    - `struct NineSliceDraw { TextureId texture{TextureId::Invalid}; Size textureSize{}; Rect regionPx{}; Insets slicePx{}; float density = 1; Color tint{255, 255, 255, 255}; TextureFilter filter = TextureFilter::Linear; };`
    - `void nineSlice(Rect dst, const NineSliceDraw& d);` The existing overloads forward with density 1.
    - `image(…)` gains a trailing `TextureFilter filter = TextureFilter::Linear`.
  - **SDL3:** a second `SDL_GPUSampler` (nearest, clamp) is created with the linear one and bound per draw.
  - **Vulkan:**
    - a second `VkSampler` is created in `create`;
    - every texture and every external binding gets a second descriptor set (nearest), allocated where its linear set is (in the texture op or `setExternal`), never in `draw`.
  - `Stats::samplersCreated` is added on both renderers.
- **Per-texture generations** (replacing 3c R26's global generation; `effect_plan.hpp`):
  - `class TextureGenerations { public: void bump(TextureId); void forget(TextureId); void setExternal(TextureId, bool); std::uint32_t of(TextureId) const; bool external(TextureId) const; };` is a hash map, and lookups allocate nothing.
  - `void layerTextureKeys(const DrawList&, const TextureGenerations&, std::vector<std::uint64_t>& out);`
    - Per `DrawList::layers` index, it computes FNV-1a 64 over (id, generation) of each texture the layer's content samples (nested content included).
    - The key is `kUncacheableTextures = ~0ull` when any sampled texture is external (R18 kept).
  - `LayerCacheState::generation` becomes `std::uint64_t textures = 0`. `planEffects(list, w, h, cached, std::span<const std::uint64_t> textureKeys, out)` replaces the `generation` parameter.
  - Both renderers bump per id on create, update, destroy and external bind.
- **External textures as skins.**
  - SDL3 `registerExternal`/`setExternalTexture` and Vulkan `registerExternal`/`setExternal` ids work in any `NineSlice::texture`, `PartSkin` or `TextureRef`, unchanged.
  - The resolver may return them, which is how a theme names an engine `VkImage`.
  - Device loss: Decisions "Texture names and the resolver".
- **Parity and crispness** (spec §6):
  - Skin scenes match between renderers within 1 per channel at scales 1, 1.5, 2 and 3.
  - Opaque art at a matching density is texel-exact on each renderer.
  - A failing case is fixed in the renderer, never by widening a tolerance (3c rule).
- **Performance budget** (§8, counted):
  - The **reference skin screen** has 24 widgets:
    - 4 checkboxes and 4 radios with image marks;
    - 2 sliders with skinned track, fill and thumb;
    - 2 progress bars with revealed fills;
    - 2 scroll areas with thumb and track skins;
    - 2 dropdowns with arrow marks;
    - 4 buttons with per-state skins cross-fading on a hover toggle every 10 frames;
    - 2 looping flipbook buttons and 1 one-shot;
    - 1 named-texture skin;
    - 1 focused button with a ring skin.
  - Over 120 measured frames, it:
    - allocates nothing;
    - leaves `layoutPasses` unchanged;
    - creates no texture, sampler or pipeline;
    - requests exactly one redraw per flipbook frame change when nothing else animates.
- **Android and iOS.**
  - `smoke_app.cpp` and `vulkan_smoke_app.cpp` each parse an in-memory theme. It gives a checkbox a `texture("probe/tick")` mark and a looping 4-frame `frames(…)` skin, with an app-side resolver over generated textures.
  - The probe reads back a pixel at the tick's centre and checks it against the tick's texel within 2. The markers are `WB_SMOKE skin-mark ok` and `WB_VK skin-mark ok`.
  - Theme files from APK assets stay Layer 4.
  - iOS builds; Metal at runtime stays a manual per-release check (`mobile.md` section 10).

## File Structure

```
include/widgetbox/skin.hpp (new)                  skin types, PartSkin, sanitise, frames
include/widgetbox/texture_id.hpp, draw.hpp, painter.hpp, theme.hpp, theme_file.hpp, context.hpp,
  widget.hpp, animation.hpp, detail/render_plan.hpp, detail/effect_plan.hpp, widgetbox.hpp,
  sdl3.hpp, vulkan.hpp
src/core/skin.cpp (new), skin_paint.hpp/.cpp (new), texture_names.cpp (new), theme.cpp,
  theme_parse.cpp, theme_file.cpp, painter.cpp, render.cpp, render_plan.cpp, effect_plan.cpp,
  widget.cpp, widget_visual.cpp, animator.cpp, animation_builder.cpp, animation_detail.hpp,
  context.cpp, toggles.cpp, range_widgets.cpp, scroll_area.cpp, dropdown.cpp, combo_box.cpp,
  text_field.cpp, number_field.cpp, hud.cpp, menu.cpp, tab_bar.cpp, toolbar.cpp, toast.cpp,
  dialog.cpp, splitter.cpp, widgets.cpp, item_view.cpp, table_header.cpp, grid_view.cpp,
  property_grid.cpp, color_picker.cpp, dock_drag.cpp, text_edit*.cpp
src/sdl3/gpu_core.hpp, gpu_core.cpp, effects.cpp, renderer.cpp
src/vulkan/pipelines.cpp, textures.cpp, effects.cpp, renderer.cpp, renderer_detail.hpp
tests/core/test_skin.cpp, test_texture_names.cpp, test_skin_widget.cpp, test_skin_animation.cpp,
  test_skin_parts.cpp, test_theme_skins.cpp (new); test_painter.cpp, test_render_plan.cpp,
  test_effect_plan.cpp, test_theme_file.cpp
tests/alloc/test_alloc_skins.cpp (new)
tests/sdl3/gpu/test_gpu_skins.cpp (new); tests/vulkan/gpu/test_vk_skins.cpp,
  test_vk_skin_parity.cpp (new), parity_scenes.hpp (skin scenes)
tests/mobile/smoke_app.cpp, vulkan_smoke_app.cpp, tools/mobile/android_smoke.sh
examples/skin_gallery/main.cpp, skins.wbtheme, badge.svg (new), examples/CMakeLists.txt
docs/guides/skinning.md (new), theming.md, animation.md, effects.md, vulkan.md, README.md,
  docs/superpowers/notes/2026-10-21-layer1a-followups.md
```

---

### Task 1: Skin types, style fields, sanitising and the cross-fade lerp

**Files:**
- Create: `include/widgetbox/skin.hpp`, `src/core/skin.cpp`, `tests/core/test_skin.cpp`
- Modify: `include/widgetbox/texture_id.hpp` (`TextureFilter`), `include/widgetbox/theme.hpp` (`NineSlice` moves out; `Style` and `StylePatch` fields), `src/core/theme.cpp` (`applyTo`, `lerp`, `resolve` sanitises skins), `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`, `tests/CMakeLists.txt`

**Interfaces:**
- Produces: every type in Decisions "Public types"; the `Style`/`StylePatch` fields of Decisions "Style and StylePatch"; `detail::sanitize(NineSlice&)`, `detail::skinFrame`, `detail::frameRegion`; and the `lerp` rule of Decisions "Per-state skins and transitions".

- [ ] **Step 1: Write the failing tests** (`test_skin.cpp`):
  - "skin values are sanitised":
    - density NaN, -2 and 0 give 1, and 1e9 gives 16;
    - count 0 gives 1 and 5000 gives 1024;
    - columns 0 and 9 (count 8) give 8;
    - fps NaN and 0 give 12, and 1000 gives 240;
    - gap 1e6 gives 4096;
    - a region (60, 60, 10, 10) in a 64 x 64 texture becomes (60, 60, 4, 4);
    - an 8-frame row of 32 px frames in a 128 px texture keeps 4 frames;
    - slices 40 and 40 on a 64 px region scale to 32 and 32.
  - "skinFrame steps at the frame rate and loops" (8 frames, 12 fps):
    - elapsed 0 gives index 0 with `nextIn` 1/12;
    - 0.5 gives 6;
    - 0.7 gives 0 with `nextIn` 0.05 (within 1e-9).
  - "a one-shot holds its last frame and reports no next change": elapsed 10 gives 7, and `nextIn` is infinite.
  - "a single-frame skin never changes".
  - "frameRegion walks the sheet by columns and gap": region (0, 0, 32, 32), columns 4, gap 2, frame 5 gives (34, 34, 32, 32).
  - "lerp blends the tint of the same skin and cross-fades different ones":
    - same image, tint white to red at 0.5, gives the `Color` lerp;
    - texture A to B at 0.3 gives `skin` B, `skinFrom` A and `skinMix` 0.3;
    - at 1, `skinFrom` is empty and `skinMix` is 1;
    - none to B at 0.3 gives an empty `skinFrom` with `skinMix` 0.3;
    - the same holds for marks.
  - "a state rule's skin-tint survives a more specific rule's new skin": rules `{Button: skin A}`, `{Button:hover: skinTint red}` and `{Button.big:hover: skin B}` resolve `Button.big` hovered to skin B tinted red.
  - "clearMark and clearFocusRingSkin win over a value in the same patch".
  - "resolve sanitises every skin, mark and ring skin it returns".
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build-ci-default` fails to compile (no `widgetbox/skin.hpp`).
- [ ] **Step 3: Implement** per the Decisions named above. Existing `NineSlice{tex, slice, size, region}` initialisers must compile unchanged.
- [ ] **Step 4: Run them to verify they pass.** `build-ci-default/tests/widgetbox_core_tests -sf="*test_skin.cpp"`, then the whole `default` job and the `nocode` job.
- [ ] **Step 5: Commit.** `feat(skin): skin types, style fields, sanitising and cross-fade lerp`

---

### Task 2: Filters, density and the inset rule in the Painter and draw data

**Files:**
- Modify: `include/widgetbox/draw.hpp` (`DrawCmd::filter`), `include/widgetbox/painter.hpp` and `src/core/painter.cpp` (`NineSliceDraw`, `nineSlice(Rect, const NineSliceDraw&)`, `image(…, TextureFilter)`, the inset rule; the doc comment's "no half-texel inset" is rewritten), `include/widgetbox/detail/render_plan.hpp` and `src/core/render_plan.cpp` (`PlannedDraw::filter`), `tests/core/test_painter.cpp`, `tests/core/test_render_plan.cpp`

**Interfaces:**
- Consumes: Task 1's `TextureFilter`.
- Produces: `NineSliceDraw`, `Painter::nineSlice(Rect, const NineSliceDraw&)`, the `image` filter parameter, `DrawCmd::filter` and `PlannedDraw::filter`, per Decisions "Draw data and renderers" and "Crispness".

- [ ] **Step 1: Write the failing tests:**
  - "a nine-slice at density 2 draws corners at half their texel size":
    - a 32 px texture, slices 8, density 2, into a 40 x 40 dst;
    - at scale 1, the corner quads are 4 px;
    - at scale 2 they are 8 px, and their uvs span exactly 8 texels.
  - "a scaled cell inside an atlas is inset by half a texel and a 1:1 cell is exact":
    - region (10, 10, 20, 20) in a 64 x 64 texture;
    - into 20 x 20 at scale 1, the uvs are exactly 10/64 and 30/64;
    - into 30 x 30, the outer uvs are 10.5/64 and 29.5/64.
  - "an edge on the texture border is never inset": region (0, 0, 20, 20) into 30 x 30 keeps u0 = 0 and v0 = 0.
  - "a rotated nine-slice insets every edge inside the texture": under `Affine2::rotate(0.3)` at 1:1 size.
  - "a destination smaller than its corners shrinks them and emits no inverted quad": a 6 x 6 dst with slices 8. Every quad has `x1 >= x0` and `y1 >= y0`.
  - "the destination snaps to whole pixels at scale 1.5": dst (10.3, 7.7, 33, 21). Every grid line is a whole pixel, and neighbouring cells share edges.
  - "nearest and linear draws never share a command": the same texture with two filters gives 2 commands, and the same filter twice gives 1.
  - "a list without filters is byte-identical to before": 3a's `sameVertex`/`sameCmd` comparison on the existing paint scene, with every `filter == Linear`.
  - "planDraws carries the filter and never merges across it".
- [ ] **Step 2: Run them to verify they fail** (compile errors).
- [ ] **Step 3: Implement.** Update existing `test_painter.cpp` nine-slice expectations only where the inset rule changes a scaled atlas edge. Name each changed expectation in the commit body.
- [ ] **Step 4: Run them to verify they pass:**
  - the core suite in the `default` job;
  - then `cmake -DJOB=shaders -P tools/ci/run.cmake`. Every existing `gpu:` case still passes, because the renderers draw every filter linearly until Task 9.
- [ ] **Step 5: Commit.** `feat(painter): texture filters, image density and the half-texel inset rule`

---

### Task 3: Texture names and the host resolver

**Files:**
- Create: `src/core/texture_names.cpp`, `tests/core/test_texture_names.cpp`
- Modify: `include/widgetbox/context.hpp`, `src/core/context.cpp` (the `update()` step, the `destroyTexture`, `deviceLost` and `resume` hooks, `largestWindowScale`, `windowScalesChanged`)

**Interfaces:**
- Consumes: Task 1's `TextureName`, `TextureRef` and `TextureResolver`.
- Produces: the `Context` API of Decisions "Texture names and the resolver"; `float Context::largestWindowScale() const`; `Signal<> Context::windowScalesChanged`.

- [ ] **Step 1: Write the failing tests:**
  - "names are interned once": the same text gives the same id, and empty gives `Invalid`.
  - "a name resolves in the next update and not before": after `textureName("a")`, `lookupTexture` is null; after `update(0)` it is the resolver's value; the resolver was called once.
  - "resolveTextureName resolves at once and reports unknown names".
  - "the resolver is never called during paint or render": a resolver that fails the test when a flag set around `render()` and `prepareFrame()` is up. Mark the names pending, then render without an update. The lookups keep their previous binding.
  - "refreshTextureName asks again and a new handle repaints without relayout": a redraw is requested, `layoutPasses` is unchanged, and `lookupTexture` gives the new id.
  - "destroying a bound texture re-resolves its names in the next update".
  - "resume after deviceLost re-resolves every name and a plain resume does not".
  - "an unresolved name emits textureNameUnresolved once per resolution".
  - "a resolver result with an invalid id or empty size counts as unresolved", plus the region clamp and the NaN density giving 1.
  - "a throwing resolver propagates from update and the other pending names resolve in the next update".
  - "a re-entrant call from inside the resolver does nothing".
  - "setTextureResolver marks every name pending".
  - "windowScalesChanged fires once in the update after the largest scale changes": `Window::setDpiScale(2)`, then `setUserScale(1.5)`, then a window destroyed.
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run them to verify they pass** (the `default`, `tsan` and `nocode` jobs).
- [ ] **Step 5: Commit.** `feat(context): texture names resolved through a host callback`

---

### Task 4: Skins on widgets: code skins, the paint helpers and focus-ring skins

**Files:**
- Create: `src/core/skin_paint.hpp`, `src/core/skin_paint.cpp`, `tests/core/test_skin_widget.cpp`
- Modify: `include/widgetbox/widget.hpp` (`setSkin`, `clearSkins`, the `StyleTrack` clocks), `src/core/widget.cpp` (resolution applies the code entries; the clocks), `src/core/animation_detail.hpp` (`WidgetVisual::skins`), `src/core/widget_visual.cpp`, `src/core/render.cpp` (`Widget::paint` through the helpers; `inkBounds` with part effects)

**Interfaces:**
- Consumes: Tasks 1 to 3.
- Produces: the code skin API of Decisions "Code skins"; every helper of Decisions "Paint helpers" (`PartSlot`, `paintSkinOrFill`, `paintMark`, `markBox`, `paintFocusRing`, `PartEffects`, `partLayerKey`); and `const Style& Widget::slotStyle(detail::PartSlot) const` (0 is `style()`, otherwise `partStyle(slot - 1)`).

- [ ] **Step 1: Write the failing tests.** They use a test widget, `SkinProbe`, with parts `{"box", "glyph"}`, whose `paintContent` calls the helpers.
  - "a code skin wins over the theme and nullopt restores it".
  - "a per-state code skin applies only in its state in specificity order": entries for `Hovered` and for `Hovered | Pressed`. Pressed while hovered picks the second, hover alone the first, and neither the theme's.
  - "setSkin on an unknown part is ignored".
  - "setSkin repaints and never relayouts".
  - "a theme hot reload keeps code skins on top" (`Theme::assign`).
  - "a hover skin cross-fades over the transition": `transitionSeconds` 0.2, then at 0.1 s:
    - a command with the old texture at vertex alpha 255;
    - then one with the new texture at vertex alpha 128 ± 1.
  - "a skin to plain fill transition draws the fill over the old skin".
  - "the skin tint multiplies the vertex colour".
  - "a reveal fill draws the whole skin clipped to the span" and "a stretch fill lays the skin over the span".
  - "a mark image replaces the shape and the shape returns without one".
  - "a focus ring skin replaces the stroke": focused with `focusVisible`. A command with that texture covers the bounds outset by `offset + width`, and there is no stroke.
  - "a named skin draws its resolved texture and region-relative sub-rect".
  - "an unresolved named skin draws nothing and no fallback".
  - "a destroyed skin texture draws nothing": the raw id is destroyed, `planDraws` skips it, and nothing crashes.
  - "part effects draw the part through its own layer": a `glyph` rule with glow gives a `DrawList::layers` entry keyed `partLayerKey(serial, 2)`.
  - "inkBounds grows by the largest part effect reach".
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement** per Decisions "Code skins", "Paint helpers" and "Per-state skins and transitions".
- [ ] **Step 4: Run them to verify they pass:** the `default` job, then the existing `test_paint.cpp` and `test_painter_layers.cpp` unchanged, then the `tsan` job.
- [ ] **Step 5: Commit.** `feat(skin): per-widget skins in code, skin and mark painting, focus ring skins`

---

### Task 5: Animated skins

**Files:**
- Create: `tests/core/test_skin_animation.cpp`, `tests/alloc/test_alloc_skins.cpp` (the paint half)
- Modify: `src/core/render.cpp` (`paintTree` resets `skinNextFrame` and records `paintedAt`), `src/core/skin_paint.cpp` (frame selection, `skinNextFrame`), `src/core/animator.cpp` (the tick rule, `timeUntilNextTimer`), `src/core/animation_detail.hpp` (the `WidgetVisual` fields, `kOwnedPropertyList`), `include/widgetbox/animation.hpp` (`SkinTint = 21`, `SkinFrame = 22`), `src/core/animation_builder.cpp` and its header (`.skinTint`, `.skinFrame`), `include/widgetbox/context.hpp` and `src/core/context.cpp` (`Window::paintCount()`)

**Interfaces:**
- Consumes: Task 4's helpers and clocks.
- Produces: Decisions "Animated skins" and "Animatable skin values"; `std::uint64_t Window::paintCount() const`.

- [ ] **Step 1: Write the failing tests:**
  - "a looping flipbook shows the frame for the time since its skin became current": hover at t = 1.0, then at t = 1.25 at 12 fps the uv region is frame 3.
  - "a one-shot pressed skin plays once and holds".
  - "re-entering the pressed state restarts a one-shot".
  - "the same skin across a state change keeps its clock".
  - "a flipbook requests one redraw per frame change": 60 updates of 1/60 s with a lone 12 fps loop give exactly 12 redraw requests (counted through `needsRedraw` after each update).
  - "a 10-second dt jump lands on the right frame and requests one redraw".
  - "timeUntilNextTimer reports the next frame change" (within 1e-9).
  - "a flipbook scrolled out of view stops requesting redraws and restarts when painted again" (in a `ScrollArea`).
  - "a hidden flipbook stops ticking" and "a finished one-shot stops ticking", both checked through `Widget::isTicking()`.
  - "Animator time scale 0 does not pause skins".
  - "SkinTint and SkinFrame tracks apply to the widget's own skin":
    - the vertex colour follows the tint;
    - `SkinFrame` 2.7 gives frame 2, and 99 clamps to the last frame;
    - the value is held after a `Hold` end, persists across a skin replacement (R23), and `clearAnimatedStyle` drops it.
  - "a SkinFrame value stops the clock-driven redraws".
  - "a flipbook inside an isolate layer changes the layer's content hash only on frame changes".
  - "skin-frame and skin-tint tracks never relayout".
- [ ] **Step 2: Write the failing allocation case** (`test_alloc_skins.cpp`): "painting skinned animated and cross-fading widgets allocates nothing per frame". It uses the reference skin screen of Decisions "Performance budget", with 30 warm-up frames, then 120 measured frames.
- [ ] **Step 3: Run them to verify they fail.**
- [ ] **Step 4: Implement.**
- [ ] **Step 5: Run them to verify they pass** (the core and alloc suites in the `default`, `tsan` and `libcxx` jobs).
- [ ] **Step 6: Commit.** `feat(skin): animated sprite-sheet skins on the frame clock, animatable tint and frame`

---

### Task 6: Image parts for the game-facing widgets

**Files:**
- Create: `tests/core/test_skin_parts.cpp` (the catalogue as data, with one entry per (type, part, box or mark) of Decisions "Parts catalogue" for this task)
- Modify: `src/core/toggles.cpp`, `range_widgets.cpp`, `scroll_area.cpp` (the `track` part), `dropdown.cpp`, `combo_box.cpp`, `text_field.cpp`, `number_field.cpp`, `hud.cpp`, `menu.cpp`, `tab_bar.cpp`, `toolbar.cpp`, `toast.cpp`, `dialog.cpp`, `splitter.cpp`, `widgets.cpp` (`Image`), `src/core/themes_builtin.cpp` (no rule for `track`: it stays transparent)

**Interfaces:**
- Consumes: Task 4's helpers.
- Produces: the game-facing rows of Decisions "Parts catalogue"; the `ScrollArea::track` part.

- [ ] **Step 1: Write the failing tests.** Each catalogue entry has a factory that puts its widget in the state where the part shows (checked, indeterminate, an overflowing tab bar, a scrolled area, …).
  - "every catalogued part draws its skin": one `SUBCASE` per entry. A theme rule `Type::part { skin: <unique texture> }` gives a `Textured` command with that id.
  - "every catalogued mark draws its image and not its shape".
  - "every catalogued part honours its tint".
  - "appending track keeps every existing part index": the `styleParts()` prefixes equal the 3c lists.
  - "a Slider fill reveals and a stretched fill follows the value".
  - "an indeterminate ProgressBar segment reveals its skin".
  - "ScrollArea's track draws under the thumb only while the bar shows".
  - "a Dropdown arrow mark draws in the markBox of the chevron".
  - "a glow on a Slider thumb layers the thumb only".
  - "Image honours image-rendering".
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement.** Every listed shape call goes through the helpers.
- [ ] **Step 4: Run them to verify they pass.**
  - Every existing widget and paint test passes **with no expectation edited**. That is the "unskinned widgets paint exactly as before" proof.
  - Then run the `default` and `nocode` jobs.
- [ ] **Step 5: Commit.** `feat(skin): image parts and marks for toggles, ranges, scrollbars, menus, tabs and HUD bars`

---

### Task 7: Image parts for the editor widgets and the catalogue's completeness

**Files:**
- Modify: `src/core/item_view.cpp` (the `track` part; row focus rings), `table_header.cpp`, `grid_view.cpp` (`track`), `property_grid.cpp`, `color_picker.cpp`, `dock_drag.cpp`, `text_edit.cpp`, `text_edit_gutter.cpp`, `text_edit_folding.cpp` (`track`, `fold-marker`), `tests/core/test_skin_parts.cpp` (the remaining entries)

**Interfaces:**
- Consumes: Tasks 4 and 6.
- Produces: the editor rows of Decisions "Parts catalogue"; the `track` parts of `ItemView`, `GridView` and `TextEdit`.

- [ ] **Step 1: Write the failing tests:**
  - "the catalogue lists every styled part of every widget". It builds one of each public widget type (a factory list in the test) and asserts that each `styleParts()` entry appears in the catalogue as a box, a mark or a text part.
  - The catalogue cases of Task 6, over the new entries.
  - "every focus ring site draws the focus ring skin": a list row, a grid cell, a tab, and a `TableBody` current row.
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run them to verify they pass:** every existing test unedited, then the `default`, `nocode` and `tsan` jobs.
- [ ] **Step 5: Commit.** `feat(skin): image parts for views, tables, grids, property grid, colour picker, docking and TextEdit`

---

### Task 8: Skins in theme files

**Files:**
- Create: `tests/core/test_theme_skins.cpp`
- Modify: `src/core/theme_parse.cpp` (the properties, `<image>` grammar, density unit, keyframe names, diagnostics), `include/widgetbox/theme_file.hpp` (`ThemeParseOptions::resolveTextureName`, `imageScale`; `ResolvedImage::density`), `src/core/theme_file.cpp` (SVG at scale, `image-set`, names resolved per parse, scale re-parse), `tests/core/test_theme_file.cpp`

**Interfaces:**
- Consumes: Tasks 1, 3 and 5 (`SkinTint`, `SkinFrame`).
- Produces: Decisions "Theme files" and "ThemeFile density and SVG at scale".

- [ ] **Step 1: Write the failing tests:**
  - "every skin property parses into its field": one case per property, with exact values.
  - "a bare image is a nine-slice with no slices".
  - "image density scales the slices": `nine-slice(image("a.png", 2x), 8)` gives `slice` 16 and `density` 2.
  - "image-set picks the smallest density at or above the scale, else the largest": with 1x, 2x and 3x, scale 1.5 gives 2x and scale 4 gives 3x.
  - "frames parses its counts and rejects fractions": `frames(image("s.png", 0, 0, 32, 32), 8, 12, 4, 2, once)` gives exact fields; `2.5` frames is the Error `expected an integer`; 2000 frames is the Error `frame count must be 1 to 1024`.
  - "texture resolves through the option and an unknown name is a Warning that keeps the skin".
  - "texture without a resolver is an Error".
  - "a texture region is relative to the resolved region".
  - "a density outside an image value is an Error".
  - "image values are allowed only in skin, mark and focus-ring-skin".
  - "skin-tint, mark-tint, skin-fit and image-rendering cascade across rules".
  - "skin-tint and skin-frame keyframes parse into SkinTint and SkinFrame tracks".
  - "SVG skins rasterise at the largest window scale and re-rasterise when it changes": a ThemeFile over a fake `read`. `setDpiScale(2)`, then `update`: the texture doubles, `density` is 2, and `reloaded` fires once.
  - "a ThemeFile reload asks the resolver again for every texture name it uses".
  - "a hot reload changes a widget's mark on the next frame".
  - "a reload between prepareFrame and render draws the prepared frame and destroys nothing it uses".
  - "a resolver that throws during a parse is an Error".
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run them to verify they pass** (the `default`, `tsan` and `nocode` jobs).
- [ ] **Step 5: Commit.** `feat(theme): skin, mark and focus-ring images, frames, densities and texture names in theme files`

---

### Task 9: Nearest sampling and per-texture generations on both renderers

**Files:**
- Modify:
  - core: `include/widgetbox/detail/effect_plan.hpp` and `src/core/effect_plan.cpp` (`TextureGenerations`, `layerTextureKeys`, `LayerCacheState::textures`, the `planEffects` signature);
  - SDL3: `src/sdl3/gpu_core.hpp`, `gpu_core.cpp` (the nearest sampler; per-id generations), `src/sdl3/effects.cpp`, `src/sdl3/renderer.cpp`, `include/widgetbox/sdl3.hpp` (`Stats::samplersCreated`);
  - Vulkan: `src/vulkan/pipelines.cpp` (the nearest sampler), `src/vulkan/textures.cpp` (the second descriptor set per texture and external), `src/vulkan/effects.cpp`, `src/vulkan/renderer.cpp`, `src/vulkan/renderer_detail.hpp`, `include/widgetbox/vulkan.hpp` (`Stats::samplersCreated`);
  - tests: `tests/core/test_effect_plan.cpp`, `tests/sdl3/gpu/test_gpu_effects.cpp`, `tests/vulkan/gpu/test_vk_effects.cpp`, `tests/alloc/test_alloc_skins.cpp` (the renderer halves).

**Interfaces:**
- Consumes: Task 2's `DrawCmd::filter` and `PlannedDraw::filter`.
- Produces: Decisions "Draw data and renderers" and "Per-texture generations".

- [ ] **Step 1: Write the failing core tests:**
  - "layerTextureKeys changes only for layers that sample the bumped id";
  - "a layer sampling an external is never cached";
  - "planEffects plans no content pass when hash, size and texture key match", and its three counterparts;
  - "layerTextureKeys reuses its output".
- [ ] **Step 2: Write the failing GPU tests**, the same names on both suites (`gpu:` and `vkgpu:`, Vulkan names prefixed "vk "):
  - "nearest sampling draws hard texel edges": a 2 x 2 texture into 64 x 64 gives four flat quadrants, each exactly one texel's colour.
  - "updating a texture a cached layer does not sample keeps it cached": `layerPasses` 0 and `layerCacheHits` up.
  - "rebinding an external every frame re-renders only the layers that sample it".
  - "no sampler or pipeline is created after setup": `samplersCreated` 2 and `pipelinesCreated` stable over 60 frames that mix filters.
  - Vulkan only: "nearest draws and external bindings are validation clean in RenderPass and Dynamic modes".
  - 3c's "updating a texture a cached layer samples re-renders it" still passes unchanged.
- [ ] **Step 3: Write the failing allocation cases:** "the SDL3 renderer draws the skin screen without allocating per frame" and the Vulkan counterpart.
- [ ] **Step 4: Run them to verify they fail.**
- [ ] **Step 5: Implement.**
- [ ] **Step 6: Run them to verify they pass:**
  - `cmake -DJOB=shaders -P tools/ci/run.cmake`, then `ctest --test-dir build-ci-shaders -R "gpu:" --output-on-failure`;
  - `cmake -DJOB=lavapipe -P tools/ci/run.cmake` on RADV, then `WB_REQUIRE_VALIDATION=1 ctest --test-dir build-ci-lavapipe -R "vkgpu:" --output-on-failure`;
  - the ASan build (`build-asan-sdl3`, logged, 0 `runtime error`).
- [ ] **Step 7: Commit.** `feat(render): nearest sampling and per-texture layer cache generations on both renderers`

---

### Task 10: Skins on the GPU: crispness, externals and parity

**Files:**
- Create: `tests/sdl3/gpu/test_gpu_skins.cpp`, `tests/vulkan/gpu/test_vk_skins.cpp`, `tests/vulkan/gpu/test_vk_skin_parity.cpp`
- Modify: `tests/vulkan/gpu/parity_scenes.hpp`. The skin scenes are:
  - nine-slices at densities 1, 1.5, 2 and 3;
  - marks;
  - revealed fills;
  - a nearest skin;
  - tints;
  - a cross-fade at 0.5;
  - the reference skin screen as a `Context` window.

**Interfaces:**
- Consumes: Tasks 4 to 9.

- [ ] **Step 1: Write the failing GPU tests** (both suites, same names):
  - "a skin at its own density is texel-exact" at scales 1, 1.5, 2 and 3, with the art's density equal to the scale. The readback equals the texels exactly (opaque art).
  - "an atlas neighbour never bleeds into a scaled skin" at 0.75, 1.5, 2 and 3. The region's neighbours are opaque red, and no pixel's red exceeds the art's maximum red.
  - "a tinted skin multiplies its texels within 1".
  - "a cross-fade at 0.5 matches the reference blend within 1".
  - "an external texture draws as a nine-slice skin": SDL3 `registerExternal`; Vulkan `registerExternal` with a host `VkImageView`.
  - "a skin whose name rebinds to a new external shows it in the next frame".
  - Vulkan: "a skin bound to an external survives device loss through the resolver", on 3b's injected-loss path. The test's resolver re-registers the external after `resume()`.
  - "a part with a custom shader composites through it": 3c's `custom_tint` shader on a `Slider::thumb` part rule.
- [ ] **Step 2: Write the failing parity tests** (3b's `ParitySession`, both modes and both target formats):
  - "every skin parity scene matches between renderers within 1" at 1, 1.5, 2 and 3;
  - "the reference skin screen matches between renderers at time 0 and time 1.25".
- [ ] **Step 3: Run them to verify they fail** (the scenes are missing).
- [ ] **Step 4: Implement** the scenes. Fix any divergence in the renderer, never by widening a tolerance. A tolerance change needs a ledgered ruling naming the measured difference.
- [ ] **Step 5: Run them to verify they pass** (as in Task 9 Step 6).
- [ ] **Step 6: Commit.** `test(render): skin crispness, external skins and renderer parity`

---

### Task 11: Mobile, the example, the guides and full verification

**Files:**
- Create:
  - `examples/skin_gallery/main.cpp`. It skins every catalogued game-facing widget from `skins.wbtheme`. Its textures are generated at startup (pixel-art buttons, a tick, an 8-frame flame sheet) and named through a `TextureResolver`. `badge.svg` shows SVG at scale. It runs through `wb::App` (SDL3), and a `--vulkan` flag runs the same window on `wb::vulkan::Presenter`.
  - `examples/skin_gallery/skins.wbtheme`, `examples/skin_gallery/badge.svg`, `docs/guides/skinning.md`.
- Modify: `examples/CMakeLists.txt`, `tests/mobile/smoke_app.cpp`, `tests/mobile/vulkan_smoke_app.cpp`, `tools/mobile/android_smoke.sh` (the probe markers), `docs/guides/theming.md`, `docs/guides/animation.md`, `docs/guides/effects.md`, `docs/guides/vulkan.md`, `README.md`, `docs/superpowers/notes/2026-10-21-layer1a-followups.md`.
  - `theming.md` changes:
    - the property table;
    - the parts table, with `track`;
    - section 7: densities, `image-set`, `texture()`, `frames()`, SVG at scale, and the inset rule replacing the padding advice.
  - `animation.md`: `skin-tint` and `skin-frame`.
  - `effects.md`: part effects, and section 10 rewritten for per-texture generations.
  - `vulkan.md`: externals as skins, and the second descriptor set.
  - The notes get a "From Layer 3d" section:
    - "Done";
    - "Rulings in force";
    - "Open": every item in Decisions "Staging and scope" "Not in 3d". The 3c entries "Effects on individual skin parts" and "One texture generation for the whole renderer" are marked done.

- [ ] **Step 1: Write the failing smoke checks.** Add `WB_SMOKE skin-mark ok` and `WB_VK skin-mark ok` to `android_smoke.sh`. A `WB_VK skin-mark fail` fails the run at once, as the effect probe does. Add an example smoke test registered like the others (`--frames 120 --exit`, offscreen).
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement** the apps' widgets and probes, the example and the guides. `skinning.md` covers:
  - the part naming;
  - the full catalogue;
  - images, marks and ring skins;
  - tints, fits and filters;
  - per-state skins and the cross-fade rule (including its translucency caveat);
  - code skins;
  - animated skins and their redraw rule;
  - texture names and the resolver contract (when it is called, threading, lifetime, throws);
  - engine images as skins;
  - crispness (densities, `image-set`, SVG at scale, the inset rule, pixelated);
  - part effects;
  - the performance budget.
- [ ] **Step 4: Run full verification.** Log each run, and check `echo $?` 0, 0 `runtime error` and 0 TSan warnings.
  - the `default`, `shaders`, `nocode`, `tsan` and `libcxx` jobs, plus gcc-15 (`-DCC=gcc-15 -DCXX=g++-15 -DBUILD_DIR=build-ci-gcc15`);
  - the `lavapipe` job on RADV;
  - the `android` job;
  - the Apple-modifier probe from the CI-repair plan.
  - MSVC, mingw, macOS and iOS are CI-only. They run after the stage merge, and the merge is not reported as finished until the next full CI run is green (`cmake -DWAIT=ON -P tools/ci/main_status.cmake`).
- [ ] **Step 5: Commit.** `docs(skin): skinning guide, skin gallery example, mobile probes`

## Revision log

- 2026-11-16: first draft.
