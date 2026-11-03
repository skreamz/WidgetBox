# WidgetBox Layer 3c: Layers and Effects (offscreen layers in draw data, the built-in effects including wobble, backdrop blur, and custom shaders, on both renderers) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Any widget subtree can render into an offscreen layer and be drawn back with built-in effects (glow, outline, drop shadow from the content's shape, dissolve, shine sweep, tint, desaturate, backdrop blur, and the mesh deformations wobble, ripple and scale pulse) or with the developer's own shader. These can be set from code or theme files and animated. They render identically on `wb::sdl3` and `wb::vulkan`, are crisp at every scale, are reused while unchanged, and degrade to plain content on a renderer or frame that cannot do them (design §2 goal 4, §6 "3c").

**Architecture:**
- **Layers are draw data.** `DrawList` gains a `layers` table. Every `DrawCmd` names the layer its content belongs to (0 is the window). A layer is composited by an `Effect::Layer` command, and a backdrop by an `Effect::Backdrop` command. Each of these carries its own geometry: a quad, or a grid mesh already deformed on the CPU.
  - Drawing every command in order and skipping the two composite kinds yields the plain content. That is the degrade rule, and today's draw is unchanged for lists without layers.
- **One GPU-free pass planner, two executors.** `wb::detail::planEffects` (core) turns a `DrawList` into an ordered list of offscreen passes, then the window pass:
  - layer content, deepest layer first;
  - spread blurs (ping-pong);
  - backdrop captures and their blurs.
  - Each pass gets its integer pixel rects and uniform blocks.
  - The SDL3 renderer records these passes inside `render()`. The Vulkan renderer records them in `prepare`, outside the host's pass. Both run the same committed shaders (`layer.frag`, `blur.frag`, `ui.vert`), so parity is structural, as in 3b.
- **Crisp by construction.** Layer content is tessellated in window pixel space (3a's transforms are already applied per vertex), and layer textures are allocated at exactly that pixel rect. Composites sample 1:1 at texel centres unless a mesh deformation moves them. Spread effects pad the layer; they never shrink the content.
- **Reuse.** Each layer carries a content hash and a stable key. A renderer re-renders a cached layer only when the hash, size or texture generation changed, and it counts every offscreen pass in its `Stats`.

**Tech Stack:** As 3b: the C++26 common subset, CMake 4.4, Ninja, doctest 2.4.12, Vulkan-Headers `vulkan-sdk-1.4.363.0`, Vulkan 1.1 floor, SDL 3.4.18, the pinned `tools/compile_shaders.cmake` tools (glslang, SPIRV-Cross, DXC), lavapipe and the validation layer in CI, and NDK r30. Compilers: GCC 16.2, Clang 23, AppleClang and MSVC (CI).

**Spec:** `docs/superpowers/specs/2026-10-31-layer3-game-kit-design.md`. This plan implements these sections:
- §2 goal 1, "Text and vector shapes stay sharp … inside every effect and on every layer", "An offscreen layer is rendered at the physical pixel size it will be shown at", and "Only what changed is rebuilt";
- §2 goal 4 in full;
- §2 goal 2's "style values" (effect parameters are animatable);
- §4 "shader compiles mid-game", "stretched low-resolution effect buffers", and "Effects or skins work only on one renderer or only on desktop";
- §5, "Effects, layers and custom shaders are described in draw data and implemented by each renderer" and "Built-in shaders ship precompiled";
- §6 "3c", "Custom shader inputs and formats", "Effects in draw data", "Crispness rule for layers", "Embedded Vulkan frame: two calls" (a host that skips prepare gets plain content), "Backdrop blur over the 3D scene", "Input follows what the player sees" (deformations do not change hit shapes), and "Parity and crispness tolerance";
- §8 crispness at 1x, 1.5x, 2x and 3x, renderer parity, pipelines created ahead of time, zero steady-state allocation, and the three checkers.

**Depends on** 3b and the CI repair, both merged to `main`.

## Global Constraints

- **Inherited from 3b's Global Constraints** (verbatim in intent):
  - the C++26 subset;
  - the library bans: `std::filesystem`, `std::format`, `std::regex`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `std::expected`, **`std::span::at`** (missing from MSVC's library), and any C++23 library feature missing from the NDK's or Apple's libc++;
  - MIT; ASCII-only public headers; `-Werror` (GCC builds with `-Wshadow`);
  - doctest test names contain no `;`; no enumerator is named `None`;
  - every new target calls `wb_set_warnings`;
  - module boundaries: core stays GPU-free, and SDL and Vulkan code stay in their modules;
  - the Vulkan loader rule (`VK_NO_PROTOTYPES`, only the host's `vkGetInstanceProcAddr`);
  - validation is an assertion in every `vkgpu:` case, and `WB_REQUIRE_VALIDATION=1` in the lavapipe job;
  - bounds are counted, never wall-clock;
  - the Android rules: only `cmake -DJOB=android -P tools/ci/run.cmake`; never touch emulator-5554, emulator-5556 or device 3B15AB00E3K00000; never run bare adb; never push.
- **MSVC proxies** (memory "CI status"):
  - Do not name a local after a member, inherited or of an enclosing class. Never use `focused`, `blurred`, `destroyed` or `scrolled` as local names inside `Widget` subclasses or their nested `Impl`s.
  - A public float field that takes literals uses `wb::OptionalFloat` or is a plain `float`, never `std::optional<float>`.
  - Tests that print through doctest are fine (`DOCTEST_CONFIG_USE_STD_HEADERS`).
- **No pipeline, shader module, render pass, descriptor set layout or sampler is created inside a frame.** They are created only in renderer creation, `addTarget`, `recreate` and `registerShader`. `Stats::pipelinesCreated` proves it on both renderers. Offscreen textures are pooled, and a pool miss inside a frame is allowed (it is growth) but counted in `Stats::layerTexturesCreated`.
- **Zero allocation per steady-state frame** for the effect paths (paint, plan, render, prepare and draw) is proven by the allocation counter, as in 3a and 3b. Growth (a new layer key, a bigger layer, a new shader) may allocate.
- **The `backend.hpp` contract.**
  - It holds unchanged for content: straight alpha, sRGB-encoded source-over, and RGBA8 premultiplied on upload.
  - Layer textures are `R8G8B8A8_UNORM` holding premultiplied, sRGB-encoded colour (Encoded output). So content composited 1:1 from a layer matches the plain drawing within 1 per channel, and exactly where opaque.
- **Shaders.** Every new stage is GLSL 450 under `src/shaders/`. It is compiled by `tools/compile_shaders.cmake` to `.spv`, `.msl` and `.dxil`, and the outputs are committed under `src/shaders/compiled/`. The `shaders` CI job's `widgetbox_shaders_up_to_date` test and the `macos` job's `metal -c` cover them. Nothing compiles shaders at runtime except SDL's own MSL path, as today.
- **Builds and verification** (3b's rules):
  - Each verification step first confirms `cmake --build <dir>` exited 0.
  - `--no-tests=error`.
  - Sanitizer and GPU output goes to a log: check `echo $?` and `grep -c "runtime error"`, and for TSan `grep -c "WARNING: ThreadSanitizer"`.
  - Local jobs: `cmake -DJOB=<default|shaders|nocode|tsan|libcxx|lavapipe|android> -P tools/ci/run.cmake`. The `lavapipe` job runs on this machine with `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/radeon_icd.json` (RADV, since the NVIDIA ICD has no headless surface). Report a step as **not run** if it is.

## Review Focus

1. **Layer rects that are degenerate or extreme.** Cases: a zero-size widget with an effect; a layer wholly clipped away or off-screen; a layer larger than the device's maximum image size; a spread radius larger than the window; a layer whose transform is singular. Expected: an empty or clipped layer emits no offscreen pass and no composite. An oversize layer is clamped to `clip ∩ viewport` padded by the spread, then to `maxLayerExtent` (8192), and if still too big it degrades to plain content. Nothing crashes, and validation stays clean. Tests: Task 2 "a wholly clipped layer emits nothing", "a zero-size widget with an effect emits nothing"; Task 3 "an oversize layer is clamped to the clip and the cap"; Task 5 and Task 6 "a layer larger than the cap draws plain content".
2. **Nesting and clipping.** Cases: a layer inside a clipped scroll area; a layer inside a layer, each with an effect; a backdrop inside a layer; a layer under a translucent parent. Expected: content is clipped exactly as without the layer; the parent clip applies to the composite; nested composites happen deepest first; opacity under a layer applies as group opacity at the composite. Tests: Task 2 "a layer inside a clipped parent keeps the parent clip on its composite", "nested layers record deepest first"; Task 3 "nested layers plan deepest first"; Task 7 "clipped and nested layers match the plain drawing".
3. **Cached layers going stale.** Cases: a texture the layer samples is updated or recreated; the glyph atlas grows; the window is resized; the device is lost and recovered; a frame is skipped (Vulkan host does not call `prepare`); the same key moves to another rect. Expected: the layer re-renders on the next frame that needs it, a skipped prepare draws plain content, and nothing shows stale pixels. Tests: Task 5 and Task 6 "updating a texture a cached layer samples re-renders it", "a moved layer re-renders"; Task 6 "draw without prepare composites nothing and draws plain content"; Task 7 "a recovered device re-renders every layer".
4. **Custom shaders that are missing or wrong.** Cases: an id never registered; registration with bytecode for the wrong stage or format (the renderer reports failure); an id registered on one renderer only; a shader released while a frame in flight uses it; a theme naming an unknown shader. Expected: registration returns `ShaderId::Invalid` with a message; an unknown id draws the layer composite plainly; a release is deferred like a texture; the theme reports a diagnostic. Tests: Task 8 "an unknown shader id composites plainly", "registering an empty blob fails with a message", "releasing a shader used by a frame in flight is deferred", "an unknown theme shader is a diagnostic".
5. **Effect parameters out of range.** Cases: NaN or infinite amplitudes, radii, angles and speeds; a negative radius; a dissolve amount outside 0..1; a grid of 0 or 10000 cells; a radius above the cap; an animation overshooting with elastic easing. Expected: everything is sanitised in `wb::detail::sanitize(Effects&)`. Non-finite values become the field's default, radii clamp to [0, 64] logical px, amounts to [0, 1], and grids to [1, 64] cells per axis. Tests: Task 1 "effect parameters are sanitised"; Task 2 "a 10000-cell grid paints at most 64 x 64 cells".

---

## Decisions

- **Staging and scope.** 10 tasks.
  - No new module. The core public types go in `include/widgetbox/effects.hpp` (in the `widgetbox.hpp` umbrella) and the GPU-free planner in `include/widgetbox/detail/effect_plan.hpp`.
  - The renderers extend in place (`src/sdl3/gpu_core.*`, `src/sdl3/effects.cpp` new; `src/vulkan/effects.cpp` new, with `pipelines.cpp` and `renderer.cpp` extended).
  - Not in 3c:
    - image skins and animated skins (3d);
    - effects on individual skin parts (3d attaches a custom shader to a skin through the same `CustomShader` value);
    - world-UI images (3f). `renderToImage` simply runs the same passes.
- **Public types** (`effects.hpp`, namespace `wb`; aggregates; units are logical pixels unless stated):
  - `enum class SpreadKind : std::uint8_t { Glow, Outline, DropShadow };` and `struct SpreadEffect { SpreadKind kind = SpreadKind::Glow; Color color{255, 255, 255, 255}; float radius = 8; Vec2 offset{}; float strength = 1; };`
    - Glow: the content's alpha blurred by `radius` and tinted, drawn under the content.
    - Outline: alpha dilated by `radius`, drawn under the content.
    - DropShadow: blurred alpha shifted by `offset`.
    - `strength` multiplies the spread's alpha (0..4).
  - `enum class ColorEffectKind : std::uint8_t { Tint, Desaturate, Dissolve, Shine };` and `struct ColorEffect { ColorEffectKind kind = ColorEffectKind::Tint; Color color{255, 255, 255, 255}; float amount = 1; float angle = 30; float width = 24; float speed = 1; std::uint32_t seed = 0; };`
    - Tint: mixes RGB toward `color` by `amount`.
    - Desaturate: mixes toward luma by `amount`.
    - Dissolve: discards where `hashNoise(px / 8, seed) < amount` and draws `color` within 2 px of the edge.
    - Shine: a band of `width`, at `angle` degrees, crossing the layer once every `1 / speed` seconds, adding `color * color.a` where the content has alpha. `speed` 0 holds the band at `amount` (0..1 across).
  - `enum class DeformKind : std::uint8_t { Wobble, Ripple, ScalePulse };` and `struct DeformEffect { DeformKind kind = DeformKind::Wobble; float amplitude = 4; float frequency = 1.5f; float speed = 1; float phase = 0; int gridX = 16; int gridY = 16; };`
    - Wobble: each mesh vertex moves by `amplitude * (sin(2π(f·v + s·t + phase)), cos(2π(f·u + s·t + phase)))`.
    - Ripple: a radial sine displacement from the centre, `amplitude * sin(2π(f·r/R − s·t + phase))` along the radius.
    - ScalePulse: uniform scale about the centre by `1 + amplitude/100 * sin(2π(s·t + phase))` (amplitude in percent).
    - `t` is `Context::time()`, and `u` and `v` run 0..1 over the layer.
  - `struct BackdropBlur { float radius = 12; Color tint{0, 0, 0, 0}; float cornerRadius = -1; };`
    - Blurs what is behind the widget's rect (its border box) by `radius`, then source-over `tint`.
    - `cornerRadius < 0` means use the style's radius.
  - `enum class ShaderId : std::uint32_t { Invalid = 0 };` and `struct CustomShader { ShaderId id = ShaderId::Invalid; std::array<float, 16> params{}; std::array<TextureId, 2> textures{}; };`
  - `struct Effects { std::optional<SpreadEffect> spread{}; std::optional<ColorEffect> color{}; std::optional<DeformEffect> deform{}; std::optional<BackdropBlur> backdrop{}; std::optional<CustomShader> shader{}; bool isolate = false; bool any() const; bool needsLayer() const; bool timeDriven() const; };`
    - Member initialisers keep partial designated initialisation warning-free.
    - `needsLayer()` is true if any of spread, color, deform or shader is set, or `isolate` is set.
    - `isolate` alone gives true group opacity.
    - `timeDriven()` is true when a deform or shine has `speed != 0`, or a shader is set.
  - `namespace detail { void sanitize(Effects&); }` (values per Review Focus 5); `Effects lerp(const Effects&, const Effects&, float t);`
    - Each optional lerps its floats and colours when both sides are set with the same kind, and otherwise snaps at `t >= 0.5`, as `Style lerp` does.
- **Widget and style API.**
  - `Widget& Widget::setEffects(std::optional<Effects> e);` sets a code override, which wins over the theme. `std::nullopt` returns to the theme's.
  - `const Effects& Widget::effects() const;` returns the resolved effects (sanitised; the override, else the style's).
  - These live in `detail::WidgetVisual`, which is allocated lazily as today.
  - `Style` gains `Effects effects{};`. `StylePatch` gains `std::optional<SpreadEffect> spread{}; std::optional<ColorEffect> colorEffect{}; std::optional<DeformEffect> deform{}; std::optional<BackdropBlur> backdrop{}; std::optional<CustomShader> shader{}; std::optional<bool> isolate{}; bool clearEffects = false;`. `clearEffects` clears the whole `Effects` at that patch, before the patch's own fields apply.
  - `Widget::inkBounds()` grows:
    - by the spread's reach, `radius * 3 + |offset|` (Glow and DropShadow, as blur sigma = radius / 2 gives a 1.5-radius tail, doubled for safety; Outline adds `radius`);
    - by the deform's reach (`amplitude`, or for ScalePulse the half-diagonal times `amplitude/100`).
  - A widget whose effects are time-driven ticks while it is drawn: `startTicking`, whose `tick` returns true and requests a redraw. It stops when it is no longer time-driven or not drawn (3a's rule for hidden targets).
- **Theme files** (`theme_parse.cpp`; rule properties; colours and lengths use the existing value grammar; lengths are in px, angles in deg; every property also takes `none` to unset):
  - `glow: <color> <radius> [<strength>]`, `outline: <color> <width>`, `shadow-shape: <color> <radius> <dx> <dy>` (the name `shadow` is taken by the box shadow);
  - `tint: <color> <amount>`, `desaturate: <amount>`, `dissolve: <amount> <edge-color> [<seed>]`, `shine: <color> <angle> <width> <speed>`;
  - `wobble: <amplitude> <frequency> <speed> [<gridX> <gridY>]`, `ripple: <amplitude> <frequency> <speed>`, `pulse: <percent> <speed>`;
  - `backdrop-blur: <radius> [<tint>]`, `shader: <name> [<p0> … <p15>]`, `isolate: true|false`, `effects: none` (sets `clearEffects`).
  - Only one of each slot applies per patch. A later property in the same slot wins, with a diagnostic `effect slot <slot> set twice` (glow, outline and shadow-shape share the spread slot; tint, desaturate, dissolve and shine share the colour slot; wobble, ripple and pulse share the deform slot).
  - `shader:` names resolve through `Context::shaderByName(std::string_view) -> ShaderId`. An unknown name gives a diagnostic `unknown shader '<name>'`, and the property is ignored.
  - Hot reload applies like every other property.
- **Animatable effect values.**
  - `AnimProperty` gains `EffectAmount = 13` (the colour slot's `amount`), `SpreadRadius = 14`, `SpreadStrength = 15`, `DeformAmplitude = 16`, `DeformPhase = 17`, `BackdropRadius = 18`, `ShaderParam = 19` (`AnimationTrack::custom` holds the index "0".."15"; any other text drops the track at start, like an unknown Custom name) and `EffectColor = 20` (the colour slot's `color`, through the key's `color`). The values are stable, and they are added to `kOwnedPropertyList`.
  - Theme keyframe names: `effect-amount`, `spread-radius`, `spread-strength`, `deform-amplitude`, `deform-phase`, `backdrop-radius`, `shader-param-<n>` (n is 0..15) and `effect-color`.
  - An animated value applies only to a slot that is set (from the style or the override). It is an offset over the resolved value, held in `WidgetVisual` like transform tracks, and never relayouts.
- **Draw data** (`draw.hpp`):
  - `Effect` gains `Layer` and `Backdrop` (appended).
  - `DrawCmd` gains `std::uint16_t layer = 0;` (the layer whose content this command is; 0 is the window) and `std::uint16_t ref = 0;` (for `Layer` and `Backdrop`, the index into `DrawList::layers` plus 1).
  - `DrawList` gains `std::vector<DrawLayer> layers;`, which `clear()` clears.
  - `struct DrawLayer { std::uint64_t key = 0; std::uint64_t contentHash = 0; IRect rect{}; std::uint16_t parent = 0; std::uint16_t depth = 0; LayerFx fx{}; };` and `struct IRect { int x = 0, y = 0, w = 0, h = 0; };`.
    - `rect` is the layer texture's pixel rect in window pixels, padded by the spread.
    - `key` is the widget's stable serial (`Widget::serial()`, a new per-Context counter; never an address).
  - `struct LayerFx { std::uint8_t spread = 0xff, color = 0xff, deform = 0xff; SpreadEffect spreadFx{}; ColorEffect colorFx{}; ShaderId shader = ShaderId::Invalid; std::array<float, 16> shaderParams{}; std::array<TextureId, 2> shaderTextures{}; float opacity = 1; float time = 0; float scale = 1; BackdropBlur backdrop{}; Rect backdropRect{}; float backdropRadiusPx = 0; };`
    - `0xff` means unset; otherwise the kind's value.
    - Lengths are converted to physical pixels at paint (`scale`).
    - The backdrop fields are used only by `Backdrop` commands.
  - **Ordering contract**, documented in `draw.hpp` and `backend.hpp`:
    - a layer's content commands are contiguous and come before its `Layer` command;
    - the `Layer` command belongs to the parent layer (`cmd.layer = parent`);
    - nested layers nest their ranges.
    - Drawing every command except `Layer` and `Backdrop` in order is the plain content, so a renderer that knows no layers only skips those two kinds.
- **Painter** (new public methods): `void beginLayer(const Effects& fx, Rect logicalBounds, std::uint64_t key);` and `void endLayer();`.
  - `beginLayer` forces a new command boundary, records the layer's start and pushes it as the current layer, so `addVertex`'s commands get `layer = current`.
  - `endLayer` computes the rect:
    - the device-space bounds of the recorded vertices, rounded out to whole pixels;
    - intersected with the current clip, padded by the spread reach in pixels;
    - clamped to the window viewport padded the same way, and to `kMaxLayerExtent = 8192` per axis.
  - Then it hashes the range (64-bit FNV-1a over the vertex, index and command bytes, rebased to the layer origin, so a pure move keeps the hash), pops, and emits the composite command in the parent layer:
    - a quad over `rect` with `uv` in 0..1, or, with a deform, a `gridX x gridY` mesh whose positions are displaced on the CPU by the deform function above (scaled to pixels);
    - vertex colour white times the layer's opacity;
    - its clip is the parent clip at `beginLayer`.
  - An empty range or an empty rect emits nothing: no `DrawLayer` and no composite.
  - Opacity pushed inside the layer bakes into content as today. Opacity at `beginLayer` (the widget's own) goes to the composite (`fx.opacity`), not into the content: that is group opacity.
  - `void backdrop(const BackdropBlur& b, Rect r, float radius);` emits a `DrawLayer` with `fx.backdrop`, plus a `Backdrop` command whose geometry is the rounded rect `r`, sampled in window pixels.
  - `paintTree` calls `beginLayer` and `endLayer` around `paint`, children and `paintOverChildren` when `effects().needsLayer()`, and calls `backdrop` before `paint` when one is set.
  - New `Painter` stacks live in `PainterScratch`, so nothing allocates once warm.
- **The shared planner** (`effect_plan.hpp`, namespace `wb::detail`, GPU-free):
  - `struct EffectPass { enum class Kind : std::uint8_t { LayerContent, BlurH, BlurV, Dilate, Capture }; Kind kind; std::uint16_t layer; IRect target; std::uint8_t src, dst; float radiusPx; };`
    - `src` and `dst` name scratch slots: 0 is the layer texture, 1 and 2 are the spread ping-pong, 3 is the backdrop.
  - `struct EffectPlan { std::vector<EffectPass> passes; std::vector<std::uint8_t> layerNeedsRender; bool any = false; };`
  - `void planEffects(const DrawList& list, int targetW, int targetH, std::span<const std::uint64_t> cachedHashes, std::uint32_t textureGeneration, EffectPlan& out);` clears `out` and keeps capacity. It orders layers by depth (deepest first). A layer whose `contentHash`, rect size and the generation match its cache entry (looked up by key through the renderer's map; `cachedHashes` holds the hash per layer index, or 0) needs no `LayerContent` pass.
    - A spread adds `BlurH` and `BlurV` (Glow and DropShadow; sigma = `radiusPx / 2`, at most 64 px of radius) or `Dilate` (Outline; a max over a disc of `radiusPx`).
    - Each `Backdrop` adds a `Capture` (the window's commands before it, plus the host scene image when given, into scratch 3 over `backdropRect` padded by 3 sigma), then `BlurH` and `BlurV`.
  - `struct LayerUniforms` (std140, 96 bytes, static_asserted): `float rect[4]; float color[4]; float spreadColor[4]; float params[4]; float params2[4]; std::int32_t mode, output, colorKind, spreadKind;`
  - `struct BlurUniforms` (48 bytes): `float dir[2]; float sigma; float radius; float srcRect[4]; std::int32_t mode, taps, pad0, pad1;`
  - `struct CustomUniforms` (176 bytes): `float rect[4]; float layerRect[4]; float time, opacity, scale; std::uint32_t state; float params[16]; std::uint32_t version; std::uint32_t pad[3]; float pad2[12];`. Its layout is the custom-shader ABI, version `kCustomShaderAbi = 1`.
  - `void planDraws(...)` (3b) skips `Layer` and `Backdrop` commands unless its new last parameter `bool effects` is true. Then it emits a `PlannedDraw` with `mode = FragMode::Layer` or `FragMode::Backdrop` and the layer index in `PlannedDraw::layer`.
- **Shaders** (`src/shaders/`):
  - `layer.frag` composites. It has three samplers at set 2, bindings 0 to 2: layer, spread and unused-white (backdrop and custom textures bind there). Its uniforms are `LayerUniforms` at set 3, binding 0.
    - It samples the layer at texel centres (`texelFetch` when the composite is undeformed, linear filtering when deformed), applies the colour effect, and draws the spread under it.
    - It applies the output mode as `ui.frag` does (Encoded, Linear and LinearScaled), and multiplies by opacity.
    - Backdrop mode samples scratch 3, clips to a rounded rect by SDF, and adds the tint.
  - `blur.frag` (`BlurUniforms`) runs a separable Gaussian with linear-tap pairs (`taps` at most 49) or the disc dilate.
  - Both use `ui.vert` and its vertex layout unchanged.
  - `tools/compile_shaders.cmake` takes the stage list `ui.vert ui.frag layer.frag blur.frag` from one variable. `src/sdl3/CMakeLists.txt` and `src/vulkan/CMakeLists.txt` embed every listed output.
  - `hashNoise` is a 32-bit integer hash (PCG), identical in GLSL and in the C++ test reference (`detail::hashNoise(std::uint32_t x, std::uint32_t y, std::uint32_t seed) -> float`).
- **Custom shaders** (spec §6).
  - The developer writes a fragment shader against `include/widgetbox/shaders/custom_effect.glsl`. It is shipped and installed, and it documents the ABI: `ui.vert`'s outputs (`vec2 uv`, `vec4 color`), set 2 bindings 0 to 2 (the layer texture, then `CustomShader::textures[0]` and `[1]`), and set 3 binding 0 `CustomUniforms`. The developer compiles it themselves.
  - Registration happens on each renderer:
    - **SDL3:** `ShaderId Renderer::registerShader(const CustomShaderDesc& d, std::string* error = nullptr);` with `struct CustomShaderDesc { std::span<const std::byte> spirv, msl, dxil; const char* mslEntry = "main0"; };`. It uses whichever format the device reports, and fails with a message when that one is empty.
    - **Vulkan:** `ShaderId Renderer::registerShader(std::span<const std::uint32_t> spirv, std::string* error = nullptr);`
  - Both build their pipelines for every declared target and the layer format at once (`pipelinesCreated`).
  - `void releaseShader(ShaderId)` is deferred until frames in flight that use it retire.
  - Ids come from a process-wide atomic counter in core (`wb::detail::nextShaderId()`), so one id can be registered on both renderers under the same number: `registerShaderAs(ShaderId, …)` on the second.
  - The id reaches draw data through `Effects::shader`. Theme files name shaders through `Context::registerShaderName(std::string name, ShaderId id)`.
  - Mesh deformation is available to custom shaders: a `DeformEffect` set alongside the shader displaces the mesh, and the custom fragment shader shades it.
  - Custom vertex shaders are not in 3c. The ABI version leaves room for them, recorded as a follow-up.
- **Renderer execution, both renderers.**
  - Layer textures and scratch textures come from a pool keyed by exact size (`RGBA8_UNORM`, colour target plus sampled usage). Entries are reused across frames; one unused for 120 frames is released.
  - The layer cache is a map from (window, key) to a pool entry, its hash, its size and the texture generation. The generation increments on every `createTexture` or `updateTexture` that the frame applies.
  - Passes run in the plan's order. Each `LayerContent` pass draws the layer's own content commands (sub-layer composites included) with `ui.frag`, using an orthographic projection of the layer rect and scissors offset by the rect origin.
  - `Stats` gain: `layerPasses`, `layerCacheHits`, `blurPasses`, `backdropCaptures`, `layerTexturesCreated`, `layerTexturesLive`, `customShadersLive`.
  - **SDL3** records the effect passes in `render()` before each window's pass, as separate `SDL_GPURenderPass`es on the same command buffer (borrowing and owning modes alike). Pool textures are created in `prepareFrame` when the previous frame's plan reported a size miss, and otherwise inside `render` (counted growth; SDL_GPU permits it outside a pass).
  - **Vulkan** records the effect passes in `prepare` (outside the host's pass) and the composites in `draw`. Pool images use dedicated memory and are kept in `SHADER_READ_ONLY_OPTIMAL` between passes, with barriers. The renderer's own render pass and framebuffers are used for layer passes (`LOAD_OP_CLEAR`). A `draw` whose frame was not prepared composites nothing: it draws plain content (`planDraws(..., effects = false)`).
  - **The scene image** for backdrop:
    - Vulkan: `DrawTarget::sceneView` (`VkImageView`, sampled in `SHADER_READ_ONLY_OPTIMAL`, sRGB-encoded premultiplied like externals) and `sceneExtent`, passed to `prepare` as `PrepareInfo { std::span<const SceneImage> scenes; }` with `struct SceneImage { WindowId window; VkImageView view; VkExtent2D extent; };`.
    - SDL3: `RenderTarget::sceneTexture`.
    - Without a scene image, the capture holds only WidgetBox content.
- **Crispness and parity** (spec §6, 3b's method).
  - A "layer identity" case renders each parity scene twice, once plain and once wrapped in an `isolate` layer, on each renderer at scales 1, 1.5, 2 and 3. Every channel of every pixel must be within 1.
  - Effect cases compare the two renderers within 2 per channel for colour effects and within 4 for blurred spreads and backdrop; the tolerances are documented in `docs/guides/effects.md`. Analytic checks pin each effect's meaning (Task 5).
  - The NVIDIA two-device skip of 3b's parity suite still applies.
- **Performance budget** (§8, counted):
  - A reference effect screen of 12 widgets is used: 4 with glow, 2 with shine, 2 with wobble, 1 with backdrop, 1 with dissolve, and 2 isolated, all animating.
  - When nothing changes but time-driven parameters, it renders with 0 `layerPasses` beyond the time-driven ones. A wobble or shine animates its composite only, with no content re-render.
  - The renderer's offscreen pass count per frame is at most `layers + 2 * spreads + 3 * backdrops`.
  - It allocates nothing per frame after warm-up, on both renderers.
  - It creates no pipeline after setup.
- **Android and iOS.**
  - The `smoke` and `vulkan` Android apps each gain one glow and one wobble widget, plus a pixel probe ("WB_SMOKE effect-glow ok" or "WB_VK effect-glow ok") that reads back a pixel inside the glow halo and checks that it is non-zero and below the content colour.
  - iOS builds the new shaders, and the `macos` job compiles the `.msl`. Metal at runtime stays a manual per-release check, as recorded in `mobile.md` §10.

## File Structure

```
include/widgetbox/effects.hpp (new)               public effect types, sanitise, lerp
include/widgetbox/detail/effect_plan.hpp (new)    passes, uniforms, planEffects
include/widgetbox/shaders/custom_effect.glsl (new)  the custom-shader ABI include (installed)
include/widgetbox/draw.hpp, backend.hpp, painter.hpp, widget.hpp, theme.hpp, animation.hpp,
  context.hpp, detail/render_plan.hpp, widgetbox.hpp
src/core/effects.cpp (new), effect_plan.cpp (new), painter.cpp, render.cpp, render_plan.cpp,
  widget_visual.cpp, theme.cpp, theme_parse.cpp, animator.cpp, animation_detail.hpp, context.cpp
src/shaders/layer.frag, blur.frag (new), compiled/layer.frag.*, blur.frag.* (generated, committed)
tools/compile_shaders.cmake, src/sdl3/CMakeLists.txt, src/vulkan/CMakeLists.txt
src/sdl3/effects.cpp (new), gpu_core.hpp, gpu_core.cpp, renderer.cpp, include/widgetbox/sdl3.hpp
src/vulkan/effects.cpp (new), pipelines.cpp, renderer.cpp, renderer_detail.hpp, textures.cpp,
  image_target.cpp, include/widgetbox/vulkan.hpp
cmake/WidgetBoxInstall.cmake                      installs custom_effect.glsl
tests/core/test_effects.cpp, test_painter_layers.cpp, test_effect_plan.cpp,
  test_theme_effects.cpp, test_effect_animation.cpp (new)
tests/alloc/test_alloc_effects.cpp (new)
tests/sdl3/gpu/test_gpu_effects.cpp, test_gpu_custom_shader.cpp (new)
tests/vulkan/gpu/test_vk_effects.cpp, test_vk_effect_parity.cpp, test_vk_custom_shader.cpp (new),
  parity_scenes.hpp (effect scenes)
tests/shaders/custom_tint.frag + compiled/ (new; a test custom shader, compiled like the built-ins)
tests/mobile/smoke_app.cpp, vulkan_smoke_app.cpp, tools/mobile/android_smoke.sh
examples/effects_gallery/main.cpp (new), examples/CMakeLists.txt
docs/guides/effects.md (new), docs/guides/theme-files.md, docs/guides/vulkan.md, README.md,
  docs/superpowers/notes/2026-10-21-layer1a-followups.md
```

---

### Task 1: Effect types, the widget and style API, sanitising and lerp

**Files:**
- Create: `include/widgetbox/effects.hpp`, `src/core/effects.cpp`, `tests/core/test_effects.cpp`
- Modify: `include/widgetbox/widget.hpp` (`setEffects`, `effects`, `serial`), `src/core/widget_visual.cpp`, `src/core/animation_detail.hpp` (the `WidgetVisual` fields), `include/widgetbox/theme.hpp` (`Style::effects`, `StylePatch` fields, `lerp`), `src/core/theme.cpp`, `src/core/render.cpp` (`inkBounds`), `include/widgetbox/widgetbox.hpp`, `CMakeLists.txt`

**Interfaces:**
- Produces: every type in Decisions "Public types"; `Widget::setEffects`, `Widget::effects`, and `std::uint64_t Widget::serial() const` (unique per Context, never reused); `detail::sanitize`, `lerp(Effects, Effects, float)`, `detail::hashNoise`, `detail::deformOffset(const DeformEffect&, Vec2 uv, Size sizePx, float time, float scale) -> Vec2`; and the ticking rule for time-driven effects.

- [ ] **Step 1: Write the failing tests** (`test_effects.cpp`):
  - "effect parameters are sanitised": NaN radius gives 8; -3 gives 0; 500 gives 64; amount 2 gives 1; amount -1 gives 0; grid 0 x 10000 gives 1 x 64; infinite speed gives 1; strength 9 gives 4.
  - "an override wins over the theme and nullopt restores it": a theme rule `{.spread = SpreadEffect{.radius = 4}}`; then `setEffects(Effects{.isolate = true})` makes `effects().spread` empty and `isolate` true; then `setEffects(std::nullopt)` gives `spread->radius == 4`.
  - "a hover rule's glow applies only while hovered" (`Hovered` state resolution).
  - "lerp blends the same kind and snaps different kinds": a glow radius of 4 to 12 at 0.5 is 8; glow to outline at 0.4 gives glow and at 0.5 gives outline; an unset side snaps at 0.5.
  - "inkBounds grows by the spread and the deform": a 100 x 40 widget with glow radius 8 grows by 24 per side; outline 3 grows by 3; wobble amplitude 5 grows by 5.
  - "a time-driven effect ticks while drawn and stops when hidden": ticking state before and after `hide()`, counted through `Context::stats().widgetsTicking`.
  - "hashNoise matches its reference values": three fixed `(x, y, seed)` triples pinned to the values the GLSL produces (Task 4 checks the same triples on the GPU).
  - "serial is unique and never reused": create, destroy, create, and compare.
- [ ] **Step 2: Run them to verify they fail.** `cmake --build build-ci-default` fails to compile (no `widgetbox/effects.hpp`).
- [ ] **Step 3: Implement** per Decisions "Public types" and "Widget and style API". The `StylePatch` merge in `theme.cpp` applies `clearEffects` first.
- [ ] **Step 4: Run them to verify they pass.** `build-ci-default/tests/widgetbox_core_tests -sf="*test_effects.cpp"`, then the whole `default` job and the `nocode` job.
- [ ] **Step 5: Commit.** `feat(effects): effect types, widget overrides, style fields, sanitising and lerp`

---

### Task 2: Layers in draw data and the Painter

**Files:**
- Create: `tests/core/test_painter_layers.cpp`, `tests/alloc/test_alloc_effects.cpp` (the paint half)
- Modify: `include/widgetbox/draw.hpp`, `include/widgetbox/backend.hpp` (the contract text), `include/widgetbox/painter.hpp`, `src/core/painter.cpp`, `src/core/animation_detail.hpp` (`PainterScratch` layer stack), `src/core/render.cpp` (`paintTree`)

**Interfaces:**
- Consumes: Task 1's `Effects`, `Widget::effects`, `serial` and `detail::deformOffset`.
- Produces: `Effect::Layer`, `Effect::Backdrop`; `DrawCmd::layer` and `ref`; `DrawList::layers`; `DrawLayer`, `LayerFx`, `IRect`; `Painter::beginLayer`, `endLayer` and `backdrop`; `kMaxLayerExtent`; the ordering contract.

- [ ] **Step 1: Write the failing tests** (`test_painter_layers.cpp`, on `Context` windows and raw `Painter`s):
  - "a list without effects is byte-identical to before": the 3a identity comparison (`sameVertex`/`sameCmd`), with every `cmd.layer == 0` and `layers.empty()`.
  - "a layer's content is contiguous and its composite follows in the parent": the command indices and `layer` and `ref` fields for a widget with glow.
  - "skipping Layer and Backdrop commands reproduces the plain list": the same window with and without `isolate`, comparing the vertices drawn by non-composite commands.
  - "the layer rect is the content's pixel bounds padded by the spread", at scales 1, 1.5, 2 and 3: a 100 x 40 widget at (10.5, 7.25) with glow radius 8. The expected rect is computed in the test from the rule (device bounds of the vertices rounded outward, then padded by `ceil(24 * scale)`), not hand-written.
  - "a wobbling widget hit-tests on its undeformed rect" (spec §6 "Mesh deformations … do not change hit shapes"): a press at a point the mesh has moved away from still hits, and a press just outside the rect where the mesh bulges does not.
  - "a pure move keeps the content hash and a changed label changes it".
  - "a wholly clipped layer emits nothing"; "a zero-size widget with an effect emits nothing".
  - "a layer inside a clipped parent keeps the parent clip on its composite".
  - "nested layers record deepest first": depth and parent fields; the inner composite in the outer layer.
  - "the widget's opacity goes to the composite, not the content": `fx.opacity == 0.5` and content vertex alpha unchanged.
  - "a wobble composite is a gridX x gridY mesh displaced by deformOffset": vertex count `(gx+1)(gy+1)`, and two vertices checked against `deformOffset` at the context's time.
  - "a 10000-cell grid paints at most 64 x 64 cells".
  - "a backdrop emits a Backdrop command before the widget's own paint".
- [ ] **Step 2: Write the failing allocation case** (`test_alloc_effects.cpp`): "painting layered, spread, wobbling and backdrop widgets allocates nothing per frame". Use the reference effect screen of Decisions "Performance budget" and the 3a convention (30 warm-up frames, then 120 measured frames, assert after the second read).
- [ ] **Step 3: Run them to verify they fail** (compile errors).
- [ ] **Step 4: Implement** per Decisions "Draw data" and "Painter".
- [ ] **Step 5: Run them to verify they pass.** Run the core and alloc suites in the `default`, `tsan` and `libcxx` jobs. Also run `cmake -DJOB=shaders -P tools/ci/run.cmake`: both renderers still pass every existing GPU case, because they skip the two new kinds.
- [ ] **Step 6: Commit.** `feat(draw): offscreen layers, composites and backdrops in draw data`

---

### Task 3: The shared effect planner

**Files:**
- Create: `include/widgetbox/detail/effect_plan.hpp`, `src/core/effect_plan.cpp`, `tests/core/test_effect_plan.cpp`
- Modify: `include/widgetbox/detail/render_plan.hpp`, `src/core/render_plan.cpp` (the `effects` flag, `FragMode::Layer` and `Backdrop`, `PlannedDraw::layer`), `tests/core/test_render_plan.cpp`

**Interfaces:**
- Consumes: Task 2's draw data.
- Produces: `EffectPass`, `EffectPlan`, `planEffects`, `LayerUniforms`, `BlurUniforms`, `CustomUniforms`, `kCustomShaderAbi`; `void layerUniforms(const DrawLayer&, OutputMode, float sdrWhiteScale, LayerUniforms& out)`; `void blurUniforms(const EffectPass&, BlurUniforms& out)`; and `planDraws(..., bool effects)`.

- [ ] **Step 1: Write the failing tests:**
  - "nested layers plan deepest first".
  - "a cached layer with the same hash, size and generation plans no content pass", and its counterpart where each of the three changing produces one.
  - "glow plans BlurH then BlurV and outline plans one Dilate".
  - "a backdrop plans Capture, BlurH, BlurV".
  - "an oversize layer is clamped to the clip and the cap".
  - "planDraws without effects skips composites and with effects emits them in order".
  - "the uniform blocks have their std140 sizes and offsets" (`static_assert`s plus `offsetof` checks for every field the shaders read).
  - "the pass count is at most layers + 2 spreads + 3 backdrops", checked on the reference effect screen.
  - "planEffects reuses its output" (capacity and data unchanged on the second call).
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement** per Decisions "The shared planner".
- [ ] **Step 4: Run them to verify they pass** (the `default` job, then the `-sf` filter).
- [ ] **Step 5: Commit.** `feat(render): GPU-free effect pass planner shared by both renderers`

---

### Task 4: The layer and blur shaders

**Files:**
- Create: `src/shaders/layer.frag`, `src/shaders/blur.frag`, `src/shaders/compiled/{layer,blur}.frag.{spv,msl,dxil}`, `include/widgetbox/shaders/custom_effect.glsl`
- Modify: `tools/compile_shaders.cmake` (the stage list variable), `src/sdl3/CMakeLists.txt`, `src/sdl3/shaders.hpp`, `src/sdl3/shaders.cpp` (a `ShaderStage` per new stage), `src/vulkan/CMakeLists.txt`, `src/vulkan/shaders.hpp`, `src/vulkan/shaders.cpp`, `cmake/WidgetBoxInstall.cmake` (installs the `.glsl`), `tests/vulkan/test_spirv_layout.cpp`

**Interfaces:**
- Consumes: Task 3's uniform layouts.
- Produces: the embedded `layer.frag` and `blur.frag` blobs on both renderers (`shaderBlob(ShaderStage::LayerFragment, …)` and `ShaderStage::BlurFragment` for SDL3; `layerFragSpirv()` and `blurFragSpirv()` for Vulkan); and the installed custom-shader include.

- [ ] **Step 1: Write the failing tests** (`test_spirv_layout.cpp`, reflecting the SPIR-V the way 3b's case does):
  - "layer.frag binds three samplers at set 2 and LayerUniforms at set 3 with the planner's offsets".
  - "blur.frag binds one sampler and BlurUniforms with the planner's offsets".
  - "custom_effect.glsl declares CustomUniforms with the planner's offsets": compile `tests/shaders/custom_tint.frag`, whose committed output Task 8 reuses.
- [ ] **Step 2: Run them to verify they fail** (no blobs).
- [ ] **Step 3: Implement** the shaders per Decisions "Shaders". Then run `cmake -P tools/compile_shaders.cmake` and commit the outputs.
- [ ] **Step 4: Run them to verify they pass:**
  - `cmake -DJOB=shaders -P tools/ci/run.cmake` (this includes `widgetbox_shaders_up_to_date`);
  - `ctest --test-dir build-ci-default -R "vk:"`;
  - `cmake --install build-ci-default --prefix build-ci-default/tests/tmp/i && test -f build-ci-default/tests/tmp/i/include/widgetbox/shaders/custom_effect.glsl`.
- [ ] **Step 5: Commit.** `feat(shaders): layer composite and separable blur shaders; custom effect ABI include`

---

### Task 5: Effects on the SDL3 renderer

**Files:**
- Create: `src/sdl3/effects.cpp`, `tests/sdl3/gpu/test_gpu_effects.cpp`
- Modify: `src/sdl3/gpu_core.hpp`, `src/sdl3/gpu_core.cpp` (pipelines for `layer.frag` and `blur.frag` per target format and for `RGBA8_UNORM`, created where `ui` pipelines are today plus in `claimWindow` and `setTarget`, never in a draw; the pool; the cache), `src/sdl3/renderer.cpp`, `include/widgetbox/sdl3.hpp` (`RenderTarget::sceneTexture`, `Renderer::Stats`), `tests/alloc/test_alloc_effects.cpp` (the SDL3 half, behind `WB_HAS_SDL3_GPU` like the existing GPU allocation cases)

**Interfaces:**
- Consumes: Tasks 2 to 4.
- Produces: SDL3 execution per Decisions "Renderer execution", the `Renderer::Stats` fields, and `RenderTarget::sceneTexture`.

- [ ] **Step 1: Write the failing GPU tests** (`gpu:` prefix; analytic checks on a 128 x 128 `RGBA8_UNORM` target):
  - "an isolate layer matches the plain drawing" at scales 1, 1.5, 2 and 3, within 1 per channel.
  - "group opacity composites once": two overlapping opaque rects in an isolated widget at opacity 0.5 give a uniform 128 over the overlap.
  - "glow lights the halo and leaves the content": a pixel 4 px outside a white square with glow radius 8 has 0 < a < 255, and the interior matches plain.
  - "outline draws a band of the given width": alpha 255 at 1 px outside the edge and 0 at 5 px outside, for width 3.
  - "drop shadow is offset": halo brighter on the offset side.
  - "tint and desaturate move colours toward their targets": pure red desaturated by 1 gives grey within 2 of luma.
  - "dissolve removes the noise cells below the amount": compare against `detail::hashNoise` per cell, at amounts 0, 0.5 and 1.
  - "shine passes once per period": the band's centre column at t = 0 and t = 0.5 / speed.
  - "wobble moves edges and keeps the centre": an edge column differs and the centre pixel matches.
  - "ripple and scale pulse displace by their functions".
  - "backdrop blurs what is behind the panel": a stripe pattern behind is smoothed inside the panel's rounded rect and unchanged outside it.
  - "a scene texture is blurred into the backdrop".
  - "an unchanged layer is rendered once": `layerPasses` 1 then 0 over five frames, with `layerCacheHits` 4.
  - "updating a texture a cached layer samples re-renders it"; "a moved layer re-renders".
  - "a layer larger than the cap draws plain content".
  - "no pipeline is created after the first frame" (`pipelinesCreated` stable across 60 frames with effects appearing and disappearing).
- [ ] **Step 2: Write the failing allocation case:** "the SDL3 renderer draws the effect screen without allocating per frame".
- [ ] **Step 3: Run them to verify they fail.**
- [ ] **Step 4: Implement** per Decisions "Renderer execution".
- [ ] **Step 5: Run them to verify they pass:** `cmake -DJOB=shaders -P tools/ci/run.cmake`, then `ctest --test-dir build-ci-shaders -R "gpu:" --output-on-failure`, then the ASan build (`build-asan-sdl3`, logged, 0 `runtime error`).
- [ ] **Step 6: Commit.** `feat(sdl3): offscreen layers, built-in effects and backdrop blur`

---

### Task 6: Effects on the Vulkan renderer

**Files:**
- Create: `src/vulkan/effects.cpp`, `tests/vulkan/gpu/test_vk_effects.cpp`
- Modify: `src/vulkan/pipelines.cpp` (layer, blur and layer-format pipelines in `create`, `addTarget` and `recreate`; a 3-sampler set layout for set 2 of the effect pipelines), `src/vulkan/renderer.cpp` (`prepare` records the passes; `draw` composites; plain content when not prepared), `src/vulkan/renderer_detail.hpp`, `src/vulkan/textures.cpp` (the pool and its barriers), `src/vulkan/image_target.cpp` (`renderToImage` runs the same passes before its pass), `include/widgetbox/vulkan.hpp` (`Stats` fields, `PrepareInfo`, `SceneImage`, `bool prepare(Frame&, VkCommandBuffer, std::uint32_t slot, const PrepareInfo& info)`, the 3-argument `prepare` kept as `prepare(frame, cmd, slot, {})`), `tests/alloc/test_alloc_effects.cpp` (the Vulkan half, on the unvalidated device as in 3b)

**Interfaces:**
- Consumes: Tasks 2 to 4.
- Produces: Vulkan execution per Decisions "Renderer execution", and the new `vulkan.hpp` names.

- [ ] **Step 1: Write the failing GPU tests** (`vkgpu:`): every Task 5 case, ported to the Vulkan fixture under the same names prefixed "vk ", plus:
  - "draw without prepare composites nothing and draws plain content";
  - "renderToImage applies effects";
  - "a frame prepared on slot 0 and another on slot 1 keep their own layer textures until retired": the deferred release, validation clean;
  - "a recovered device re-renders every layer" (3b's injected-loss path);
  - "layer passes are validation clean in RenderPass and Dynamic modes".
- [ ] **Step 2: Write the failing allocation case:** "the Vulkan renderer prepares and draws the effect screen without allocating per frame".
- [ ] **Step 3: Run them to verify they fail.**
- [ ] **Step 4: Implement** per Decisions "Renderer execution".
- [ ] **Step 5: Run them to verify they pass:** `cmake -DJOB=lavapipe -P tools/ci/run.cmake` on RADV (`VK_DRIVER_FILES=/usr/share/vulkan/icd.d/radeon_icd.json`), then `WB_REQUIRE_VALIDATION=1 ctest --test-dir build-ci-lavapipe -R "vkgpu:" --output-on-failure`. Report lavapipe itself as not run if it is not installed.
- [ ] **Step 6: Commit.** `feat(vulkan): offscreen layers, built-in effects and backdrop blur in prepare and draw`

---

### Task 7: Renderer parity and crispness for effects

**Files:**
- Create: `tests/vulkan/gpu/test_vk_effect_parity.cpp`
- Modify: `tests/vulkan/gpu/parity_scenes.hpp` (effect scenes: one per built-in effect, clipped and nested layers, a backdrop, and the reference effect screen as a `Context` window), `docs/guides/effects.md` (tolerances, written in Task 10; the numbers are pinned here)

**Interfaces:**
- Consumes: Tasks 5 and 6.

- [ ] **Step 1: Write the failing tests** (3b's `ParitySession`, both modes and both target formats):
  - "every parity scene wrapped in an isolate layer matches its plain drawing on both renderers", at scales 1, 1.5, 2 and 3, within 1.
  - "colour effects match between renderers within 2".
  - "spread and backdrop effects match between renderers within 4".
  - "clipped and nested layers match the plain drawing".
  - "the reference effect screen matches between renderers at time 0 and time 1.25", at fixed `Context` time through the injectable clock.
- [ ] **Step 2: Run them to verify they fail** (scenes missing).
- [ ] **Step 3: Implement** the scenes. Fix any divergence in the renderer, never by widening a tolerance. A tolerance change needs a ledgered ruling naming the measured difference.
- [ ] **Step 4: Run them to verify they pass** (as in Task 6 Step 5, plus the `shaders` job).
- [ ] **Step 5: Commit.** `test(render): effect parity and crispness across renderers and scales`

---

### Task 8: Custom shaders

**Files:**
- Create: `tests/shaders/custom_tint.frag` (multiplies the layer by `params[0..3]` and samples `textures[0]` at `uv`), `tests/shaders/compiled/custom_tint.frag.{spv,msl,dxil}` (compiled by the same tool through a second list variable, `WB_TEST_SHADERS`, checked by `widgetbox_shaders_up_to_date`), `tests/sdl3/gpu/test_gpu_custom_shader.cpp`, `tests/vulkan/gpu/test_vk_custom_shader.cpp`
- Modify: `src/core/effects.cpp` (`detail::nextShaderId`), `include/widgetbox/context.hpp` and `src/core/context.cpp` (`registerShaderName`, `shaderByName`), `src/sdl3/effects.cpp`, `include/widgetbox/sdl3.hpp` (`CustomShaderDesc`, `registerShader`, `registerShaderAs`, `releaseShader`), `src/vulkan/effects.cpp`, `src/vulkan/pipelines.cpp`, `include/widgetbox/vulkan.hpp` (`registerShader`, `registerShaderAs`, `releaseShader`). The theme's `shader:` property lands in Task 9.

**Interfaces:**
- Consumes: Tasks 3 to 6.
- Produces: the custom-shader API per Decisions "Custom shaders".

- [ ] **Step 1: Write the failing tests** (on both renderers, under the same names prefixed by the suite):
  - "a registered custom shader shades the layer with its params and textures": analytic, half the red channel, etc.
  - "params animate through ShaderParam tracks": a 3a animation on index 0 changes the output over frames.
  - "a custom shader with a wobble deform is displaced".
  - "an unknown shader id composites plainly".
  - "registering an empty blob fails with a message", and "registering bytecode of the wrong stage fails with a message" (Vulkan: `vkCreateShaderModule` succeeds but `vkCreateGraphicsPipelines` fails; the message names the target).
  - "registration creates its pipelines at once and none later" (`pipelinesCreated` before and after, then 60 frames).
  - "releasing a shader used by a frame in flight is deferred".
  - "one id registered on both renderers draws the same within 2" (on the parity session).
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement** per Decisions "Custom shaders".
- [ ] **Step 4: Run them to verify they pass:** the `shaders` and `lavapipe` jobs as in Tasks 5 and 6, and the core suite.
- [ ] **Step 5: Commit.** `feat(effects): custom shaders registered with each renderer and referenced from widgets and themes`

---

### Task 9: Effects in theme files and animations

**Files:**
- Create: `tests/core/test_theme_effects.cpp`, `tests/core/test_effect_animation.cpp`
- Modify: `src/core/theme_parse.cpp` (the rule properties, keyframe names and diagnostics), `include/widgetbox/animation.hpp` (`AnimProperty` values 13 to 20), `src/core/animator.cpp`, `src/core/animation_detail.hpp` (`kOwnedPropertyList`, effect offsets in `WidgetVisual`), `include/widgetbox/animate.hpp` or wherever the fluent builder lives (`.effectAmount(from, to)`, `.spreadRadius(from, to)`, `.deformAmplitude(from, to)`, `.shaderParam(i, from, to)`)

**Interfaces:**
- Consumes: Tasks 1 and 8 (`shaderByName`).
- Produces: the theme syntax and the animatable properties per Decisions "Theme files" and "Animatable effect values".

- [ ] **Step 1: Write the failing tests:**
  - "every effect property parses into its slot", one case per property, with exact field values.
  - "none unsets a slot and effects: none clears them all".
  - "a slot set twice in one rule keeps the later and reports it" (the diagnostic text).
  - "an unknown theme shader is a diagnostic".
  - "a hot reload changes a widget's glow on the next frame".
  - "effect keyframes animate without relayout": `layoutPasses` unchanged over the animation.
  - "an EffectAmount track on a widget with no colour effect does nothing".
  - "a ShaderParam track with a bad index is dropped at start".
  - "an elastic overshoot is sanitised" (dissolve amount stays within 0..1 in the draw data).
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run them to verify they pass** (the `default`, `tsan` and `nocode` jobs).
- [ ] **Step 5: Commit.** `feat(theme): effect properties, effect keyframes and animatable effect values`

---

### Task 10: Mobile, the example, the guides and full verification

**Files:**
- Create: `examples/effects_gallery/main.cpp`, which shows every built-in effect, a backdrop over a moving pattern and the test custom shader, through `wb::App` (SDL3), with a `--vulkan` flag that runs the same window on `wb::vulkan::Presenter`. Also create `docs/guides/effects.md`.
- Modify: `examples/CMakeLists.txt`, `tests/mobile/smoke_app.cpp`, `tests/mobile/vulkan_smoke_app.cpp`, `tools/mobile/android_smoke.sh` (the effect probe markers), `docs/guides/theme-files.md`, `docs/guides/vulkan.md` (`PrepareInfo`, scene images, the skipped-prepare rule), `README.md` (the feature list), `docs/superpowers/notes/2026-10-21-layer1a-followups.md`. The notes record these follow-ups:
  - custom vertex shaders;
  - effects on skin parts (3d);
  - Metal at runtime on iOS still manual;
  - DXIL verified only by compilation.

- [ ] **Step 1: Write the failing smoke checks.** Add the markers to `android_smoke.sh` (`WB_SMOKE effect-glow ok`, `WB_VK effect-glow ok`). Add an example smoke test registered in `examples/CMakeLists.txt` like the other examples (`--frames 120 --exit`, offscreen).
- [ ] **Step 2: Run them to verify they fail.**
- [ ] **Step 3: Implement** the apps' widgets and probes, the example, and the guides. `effects.md` covers:
  - every effect, its parameters and theme syntax;
  - the layer and crispness rules;
  - the degrade rule;
  - the custom-shader ABI (the `CustomUniforms` table, bindings, version and compilation commands for SPIR-V, MSL and DXIL);
  - the backdrop scene image;
  - the tolerances from Task 7;
  - the performance budget.
- [ ] **Step 4: Run full verification** (each logged, `echo $?` 0, 0 `runtime error`, 0 TSan warnings):
  - the `default`, `shaders`, `nocode`, `tsan`, `libcxx` and gcc-15 jobs (`-DCC=gcc-15 -DCXX=g++-15 -DBUILD_DIR=build-ci-gcc15`);
  - the `lavapipe` job on RADV;
  - the `android` job;
  - the Apple-modifier probe from the CI-repair plan.
  - MSVC, mingw, macOS and iOS are CI-only: they run after the stage merge, and the merge is not reported as finished until the next full CI run is green (`cmake -DWAIT=ON -P tools/ci/main_status.cmake`).
- [ ] **Step 5: Commit.** `docs(effects): effects guide, gallery example, mobile probes`

## Revision log

- 2026-11-03: first draft.
