# WidgetBox Layer 3: Game Kit — Design

Status: approved by the user (2026-10-31). This extends the approved overall design (`docs/superpowers/specs/2026-10-21-widgetbox-design.md`, §7 "Layer 3"). That document still binds everything not changed here, and so do the Layer 1 and Layer 2 guarantees.

## 1. Intent

The user is building a 3D game, played online, on WidgetBox. Its engine renders with Vulkan. Layer 3 supplies what that game's UI needs:
- every standard game screen: main menu, settings, pause, inventory, lobby and server lists, chat, dialogue;
- above all, the HUD.

The game is played with a gamepad (or keyboard and mouse) on desktop, and with touch or a gamepad on phones.

WidgetBox will be released publicly. The user's game is the first user, not the only one: "This UI library shouldn't be catered for only my engine/editor." Everything here must fit the range of engines people bring (their own Vulkan setup, threading and input), not one engine's choices.

What they said:
- Played with "both" gamepad and touch, "every standard screen you will normally find in games, but it should definitely be useful for HUDs".
- The game is 3D. Every HUD piece proposed was right: animated bars and counters; screen-anchored widgets (minimap, compass, crosshair) safe on notches and TV overscan; labels that follow world objects (name plates, quest markers, damage numbers), with an edge arrow when the target is off-screen; UI rendered inside the 3D scene; touch controls with a virtual stick and buttons; button prompts that switch between gamepad and touch icons; and all of it cheap.
- The UI "should be skinnable, or a way for a dev to use another texture for a UI element". They want all of: per-widget skins set in code, images for every part (ticks, tracks, fills, scrollbars), animated skins (sprite sheets, flipbooks), and engine-asset textures named from theme files. Plus shader effects.
- Effects: both a built-in set (glow, outline, dissolve, shine sweep, blur behind a panel) and the developer's own shaders. "A wobble effect is one of them."
- The engine renders with Vulkan "at the moment". WidgetBox ships a Vulkan renderer.
- Animation is authored in code and in theme files; a visual timeline editor comes later.
- No split screen and no local multiplayer: "everything over network".
- What would make them wince: "laggy or blurry UI, it has to be fast and crisp".

## 2. Goals

1. **Fast and crisp (the user's bar).** UI never adds visible frame time and never looks soft.
   - Text and vector shapes stay sharp at every scale, inside every effect and on every layer. Nothing is drawn at a low resolution and stretched up. An offscreen layer is rendered at the physical pixel size it will be shown at.
   - A HUD that updates every frame costs a small, measured amount of CPU and GPU time (§8).
   - Only what changed is rebuilt. A health bar moving does not relayout the screen.
2. **Animation.** Tweens and sequences over any animatable property: position offset, scale, rotation, opacity, colour, and style values. They have easing curves, delays, staggers ("one after another"), loops, parallel and sequential groups, and completion callbacks.
   - In code: a fluent builder, roughly `animate(panel).slideFrom(Edge::Left).fade(0, 1).then(...)`. Exact API is the builder's.
   - In theme files: named animations and triggers (on appear, on disappear, on state change), so an artist tunes timing without recompiling, and hot reload applies.
   - Animations never change layout unless asked: transform and opacity animate visually, without relayout.
   - The data model leaves room for a later timeline editor (animations are data, not only code).
3. **Full skinning.**
   - Every part of every widget can be drawn from an image, including the parts drawn as shapes today: checkbox tick, radio dot, slider track and fill, progress fill, scrollbar track and thumb, dropdown arrow, focus ring.
   - Skins per state (hover, pressed, focused, disabled, checked...), each with its own tint.
   - A skin set directly on one widget in code, without a theme rule, which wins over the theme.
   - Animated skins: sprite-sheet and flipbook frames with a frame rate, looping or one-shot.
   - Textures named in theme files resolved through a host callback, so they can come from the engine's asset system (by name or handle), not only from file paths.
4. **Effects.**
   - **Layers:** any widget subtree can render into an offscreen layer and be drawn back with an effect. Layers are crisp (goal 1) and are reused while their content does not change.
   - **Built-in effects:** glow, outline, drop shadow from the content's shape, dissolve, shine sweep, backdrop blur (blur what is behind a panel), colour tint and desaturate, and **wobble**: a mesh deformation that moves the shape, not only its pixels (also ripple and scale pulse). They are set from code or the theme and are animatable. All run on every supported platform and on both renderers.
   - **Custom shaders:** a developer attaches their own shader to a widget, a skin or a layer. WidgetBox passes it a fixed, documented set of inputs: the rect, time, widget state, the layer texture, extra textures, and a small block of user parameters (animatable). Mesh deformation is available to custom shaders too.
5. **A Vulkan renderer** (`wb::vulkan`), a second `RendererBackend` next to the SDL3 one.
   - It records into a command buffer and render pass the engine already has open, so the HUD draws in the same frame as the scene, with no copy. It can also own its own frame for a standalone app.
   - It renders a WidgetBox window or layer into a Vulkan image the engine owns (in-world screens).
   - The engine's own `VkImage`s can be used as textures and skins by handle.
   - It runs on desktop and Android. iOS uses it through MoltenVK where the host chooses; the SDL3 renderer remains available everywhere.
   - Everything the SDL3 renderer draws, it draws identically (the snapshot and pixel tests prove parity).
6. **Controller navigation for games.** One player, one focus cursor.
   - Explicit focus maps: "down from here goes there", overriding the spatial guess.
   - Focus memory per screen and per container: returning to a screen restores its focus.
   - Shoulder buttons switch tabs; triggers and other buttons are bindable to commands.
   - Focus moves wrap or stop per container; a screen stack (push a menu, back with B) restores focus on pop.
   - Button prompts: icons for the current device family (Xbox, PlayStation, Nintendo, keyboard and mouse, touch), switching live when the player switches device. The prompt images come from the theme. A default permissively licensed prompt set ships (builder's choice, for example a CC0 set).
7. **Scaling presets.** Desktop, TV (10-foot, overscan-safe), handheld and phone presets, each a set of tokens (scale, minimum touch and focus target sizes, font sizes, safe margins), switchable at runtime. Safe areas cover notches, rounded corners and TV overscan.
8. **HUD building blocks.**
   - Bars and counters that animate between values, including a "lagging" second bar (damage taken drains after a delay).
   - Anchoring to screen corners and edges inside the safe area.
   - World-anchored widgets: a widget follows a 3D position through a host projection callback (the engine's camera). When the target is behind the camera or off-screen, it either hides or becomes an edge indicator clamped to the screen border, pointing toward the target. Distance can fade or scale it.
   - Cheap transient elements: damage numbers and pop-ups from a pool, with no per-element allocation or relayout of the screen; hundreds on screen at once stay within budget.
   - Minimap and compass as building blocks: a masked, rotating texture or widget view and a scrolling strip with markers. The map content is the host's.
   - Touch controls: a virtual joystick (fixed or floating), touch buttons with hold and repeat, multitouch (stick and buttons at once), laid out in the safe area, shown only while touch is the active input.
9. **UI in the 3D world.** A WidgetBox window rendered into a texture the engine puts on a surface (a terminal, a sign). Input reaches it from the engine: the host turns a ray hit into texture coordinates and WidgetBox treats them as a pointer, and gamepad focus can enter it. It updates only when it changes.
10. **An example game UI.** One example builds a main menu, settings, pause, inventory, a lobby list, chat and a full HUD (bars, minimap, compass, crosshair, name plates, quest markers, damage numbers, touch controls, button prompts), using skins, animation and effects. It runs on desktop, Android and iOS, through both the SDL3 and the Vulkan renderers, over a simple 3D scene the example draws itself.

## 3. Non-goals

- A game engine, scene graph, camera or physics. The world anchors and world UI take the host's projection and ray hits.
- Map or minimap content. WidgetBox draws what the host gives it.
- Local multiplayer: no split screen, no second focus cursor.
- Networking.
- A visual animation timeline editor (later; the data model must allow it).
- A shader authoring tool or a shader language. Custom shaders are compiled by the developer.
- Gestures (pinch, swipe, long press) and momentum scrolling: Layer 4. Layer 3's touch controls use plain multitouch pointers.
- Renderers other than SDL3 and Vulkan (Direct3D, Metal, OpenGL) in this layer; the backend interface must not prevent them.

## 4. Anti-goals: it fails if…

- The UI lags: a HUD with animated bars, a hundred damage numbers and a dozen world markers takes visible frame time, or causes hitches (allocation spikes, relayout every frame, shader compiles mid-game).
- The UI is blurry anywhere: soft text, blurry layers, stretched low-resolution effect buffers, or soft edges after scaling.
- Effects or skins work only on one renderer or only on desktop.
- The Vulkan renderer forces the engine into WidgetBox's frame structure (its own render pass, queue or swapchain) when embedded.
- Skinning needs a custom widget subclass for something an image or a theme rule should do.
- It breaks Layer 1 or Layer 2 guarantees: lifetime safety, no user-written event loop, embedded mode, mobile running, the editor kit's behaviour and look.

## 5. Constraints

All Layer 1 and Layer 2 constraints still hold:
- C++26 (the subset all target compilers support), CMake, static libraries, MIT licence, ASCII public headers.
- The iOS 15 and Android NDK library bans: no `std::filesystem`, `std::format`, `std::regex`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `std::expected`, and no C++23 library feature missing from NDK or Apple libc++.
- The core takes no OS calls and knows no GPU API. Effects, layers and custom shaders are described in draw data and implemented by each renderer. Vulkan code lives only in the `wb::vulkan` module; SDL code only in `wb::sdl3`.
- The Vulkan module depends on the Vulkan headers and loader only (plus MoltenVK on iOS when the host picks it). No other heavy dependency without strong reason. Built-in shaders ship precompiled for every format each renderer needs, so no shader compiler is needed at runtime or by the user.
- Bounds are counted, never wall-clock, in tests. Animation time comes from the frame clock and is injectable for tests.
- Android testing runs only through `cmake -DJOB=android -P tools/ci/run.cmake` on the isolated test emulator; the user's own emulators and phone are never touched.

## 6. Decisions

These are my calls unless the user said otherwise.

- **Staging.** Layer 3 ships in seven sub-plans, each usable on its own. The order follows dependencies:
  - **3a — Animation:** the tween and sequence engine, transforms and opacity without relayout, theme-file animations and triggers, and the frame clock. HUD bars and counters build on it.
  - **3b — Vulkan renderer:** parity with the SDL3 renderer for today's draw data, embedded (host command buffer) and standalone, render-to-image, external images, device loss and Android lifecycle.
  - **3c — Layers and effects:** offscreen layers in draw data, the built-in effects including wobble, and the custom-shader interface, on both renderers.
  - **3d — Full skinning:** image parts for every widget, per-widget skins in code, state tints, animated skins, and the host texture resolver for theme files.
  - **3e — Game navigation and input:** focus maps and memory, the screen stack, bindable buttons, device-family detection and button prompts, the scaling presets, overscan, and touch controls.
  - **3f — HUD and world UI:** world-anchored widgets and edge indicators, pooled transient elements, minimap and compass blocks, and UI rendered into the world with injected input.
  - **3g — The example game UI** (goal 10), plus the guides.
- **Custom shader inputs and formats.** A custom shader is registered once with the renderer and referenced by id from draw data, a style or a widget. The host supplies bytecode in the format each renderer asks for: SPIR-V for Vulkan; for SDL3 GPU, whichever format the device reports (SPIR-V, MSL or DXIL). The fixed input block and the vertex layout are documented and versioned. Built-in effects are not custom shaders: they ship inside each renderer.
- **Effects in draw data.** Draw data grows a way to say "render this range into a layer, then draw the layer with effect E and parameters P", and a deformable grid mesh for wobble-class effects. The exact encoding is the builder's, as long as a renderer without layer support can still draw the content plainly (effects degrade, content never disappears).
- **Crispness rule for layers.** A layer's texture is allocated at the physical pixel size it is drawn at, including the current scale animation's peak where the builder can bound it; effects that spread (glow, blur) pad the layer instead of shrinking the content.
- **Button prompt device detection** comes from the platform backend (SDL3 reports the gamepad type). The "last used device" switches on the first real input from another device, with a small dead zone so stick drift does not flicker the prompts.
- **Embedded Vulkan frame: two calls.** Vulkan cannot draw into another image while the engine's render pass is open, and layers, effects, world-UI images and texture uploads all need that. So the embedded API has a "prepare" call the host makes outside any render pass (before its main pass begins), where WidgetBox records uploads and offscreen work into the host's command buffer, and a "draw" call inside the host's pass. This is the usual shape for UI libraries in engines and is not taken to break anti-goal 4. A host that skips "prepare" still gets plain content (effects degrade, per the rule above).
- **Vulkan baseline and target variety (for a public library).**
  - Vulkan 1.1 is the floor (Android coverage). Dynamic rendering is used where present (core 1.3 or `VK_KHR_dynamic_rendering`); otherwise the host passes its `VkRenderPass` and subpass.
  - The host declares its target at setup: colour format, sample count, render pass or dynamic rendering, and frames in flight. Pipelines are built then, never mid-frame; a host with several targets declares each.
  - UNORM, sRGB and floating-point (HDR, before tonemapping) colour targets are all supported. The renderer meets backend.hpp's sRGB-encoded blending contract on each: shader-side conversion where fixed-function blending cannot, documented where a target type makes exact equality impossible (translucent pixels on sRGB targets, as Layer 1 already documents). HDR targets take a UI brightness ("paper white") parameter.
  - No depth attachment is required; one bound by the host is left untouched.
- **Threading.** Two host shapes are supported. Recording on the UI thread works as today. For engines that record on a render thread or a frame behind, the frame's draw data (and the texture changes it relies on) can be taken as an immutable snapshot on the UI thread and recorded later on another thread; resources it uses stay alive until the host says that frame's GPU work is done (frames in flight). The UI thread still owns all widgets.
- **Input from any host.** The core event API grows what SDL3 provides today, so a host with its own input feeds the same information: gamepad type (Xbox, PlayStation, Nintendo, generic), analog sticks and triggers, touch with ids, and device changes. `wb::sdl3::Platform` fills them; other hosts call the same entry points. Standalone Vulkan apps get their surface from the SDL3 platform, or from a `VkSurfaceKHR` the host supplies.
- **Backdrop blur over the 3D scene.** The host may hand WidgetBox an image of the scene for the frame (with its layout and sync described); then backdrop blur blurs the scene. Without one, backdrop blur blurs only WidgetBox content behind the panel. Standalone apps always have the full backdrop.
- **Input follows what the player sees.** Hit-testing, focus rings and pointer injection follow visual transforms (translate, scale, rotate) from animation, so a button sliding in or scaled up is clickable where it appears. Mesh deformations (wobble, ripple) do not change hit shapes; the undeformed transformed rect is used.
- **Parity and crispness tolerance.** Content without effects matches between renderers and against the plain drawing within 1 per channel per pixel (exact where both are software-rendered). Effects (blur, glow, dissolve) are compared with a small documented tolerance. CI runs the Vulkan suite on a software implementation (lavapipe) and the Android test emulator; real devices are manual checks per release.
- **World projection** is a host callback from a 3D position to a screen position plus a "visible / behind camera" flag; WidgetBox does not take matrices.

## 7. Prior work this must respect

- Layer 1: lifetime rules (DispatchGuard, deferred removal, ScopedConnection, timers cancelled with their owner); per-state style transitions (`transitionSeconds`), which 3a extends rather than replaces; `userScale` and safe insets (`respectSafeArea`, `contentRect`); SDF text (`Effect::SdfText`) and the glyph atlas; external textures in `wb::sdl3`; lifecycle (suspend, resume, device reset re-creating every texture).
- Layer 1 theming: nine-slice skins with regions, theme files with hot reload, `ImageAsset` decoding. 3d extends these.
- Layer 1 gamepad focus navigation (`GamepadEvent`, spatial focus moves) and touch basics. 3e builds on them.
- The draw-data contract in `backend.hpp` (straight alpha, sRGB-encoded source-over). The Vulkan renderer must match it exactly.
- Open follow-ups touching this layer (see `docs/superpowers/notes/2026-10-21-layer1a-followups.md`): theme images decoded on the UI thread, theme assets packaged into the APK or bundle, mobile theme loading unverified on a device.

## 8. Quality bar

The overall design's bar, plus:
- **Performance tests per sub-plan**, desktop and Android (on the test emulator where it can measure; otherwise counted work):
  - A reference HUD (animated bars, minimap, compass, 20 world markers, 100 live damage numbers, touch controls) updates and paints within 1 ms of CPU per frame on the desktop CI machine, and allocates nothing per frame in steady state.
  - A screen push with an animated transition never relayouts more than the screens involved.
  - Shaders and pipelines are created ahead of time (at registration or load), never during a frame that draws them for the first time.
- **Crispness tests:** snapshot tests at several scales (1x, 1.5x, 2x, 3x) prove text and edges inside layers and effects match the plain drawing pixel for pixel where no effect alters them.
- **Renderer parity:** the same snapshot suite runs through both renderers.
- Behaviour tests for animation timing (injected clock), focus maps and memory, prompt switching, world anchoring and edge clamping, and pointer injection into world UI.
- Everything is checked under the address, undefined-behaviour and thread checkers, as in Layer 2.

## 9. Left to the builder

- Exact class names, the animation builder's API and the theme-file syntax for animations and effects, consistent with Layer 1 and 2 naming.
- The draw-data encoding of layers, effects and meshes (within §6).
- The Vulkan renderer's internal structure (pipelines, descriptor management, staging, synchronisation), as long as it meets §2.5 and the anti-goals.
- The blur, glow and outline algorithms, and the wobble mesh density.
- How pooled transient elements are represented, as long as they stay allocation-free in steady state.
- The default button-prompt icon set, within the licence rules.
