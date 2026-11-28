# WidgetBox Layer 3g: The Example Game UI (a playable example with every standard game screen and a full HUD over a real GPU scene, on both renderers, desktop and mobile) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:**
- One example, `widgetbox_game_ui`, builds:
  - a main menu, settings, pause, an inventory, a lobby (server list), chat;
  - a full HUD: bars, minimap, compass, crosshair, name plates, quest markers, damage numbers, touch controls and button prompts.
- It uses skins, animation and effects throughout.
- It draws its own small 3D scene with the GPU, and WidgetBox draws on top in the same frame, the way an engine embeds it.
- It runs through the SDL3 renderer (borrowing) and the Vulkan renderer (embedded `prepare`/`draw`).
  - Desktop runs both.
  - The Android test emulator runs both.
  - iOS runs the SDL3 path in its headless CI smoke. Vulkan on iOS stays compile-only, by the user's choice.
- The in-world terminal is a live `WorldScreen`, rendered into a texture and clicked by ray.
- Backdrop blur on the pause menu blurs the real 3D scene.
- A guide explains how to structure a game UI on WidgetBox and embed it under an engine scene.

(design §2 goal 10, §6 "3g … plus the guides", and the 3f carry-overs. User rulings, 2026-11-28: a real GPU scene through the embedded renderers; desktop and Android run both renderers, and iOS runs SDL3 only.)

**Architecture:**
- **The example is split into a GPU-free core and thin hosts.**
  - `examples/game_ui/core/` is a static library, `widgetbox_game_ui_core`, that links only `widgetbox::core`. It holds:
    - the simulated game world;
    - camera math;
    - scene geometry as plain vertex arrays;
    - procedural textures;
    - every screen, and the `GameUi` that wires them together.
  - Tests drive the core headlessly through its own doctest target, `widgetbox_game_ui_tests`.
  - `examples/game_ui/host/` holds:
    - the SDL3 host: an SDL_GPU device, its scene pipeline, and a borrowing `wb::sdl3::Renderer`;
    - the Vulkan host: its own swapchain and render pass, its scene pipeline, and an embedded `wb::vulkan::Renderer`;
    - a headless host: no GPU, UI only, used by iOS CI and as a fallback.
- **One camera feeds the scene and the HUD.** The core's `Camera` gives the view-projection matrix the scene shaders use. The same matrix gives the `WorldProjector` that anchors and transients use, so name plates sit exactly on the cubes they label.
- **The scene is the example's, not the library's.**
  - Lit, vertex-coloured, low-poly geometry: a ground grid, crates, pillars and enemy cubes, plus one textured quad for the terminal.
  - GLSL shaders are precompiled by `tools/compile_shaders.cmake` into a third stage, `WB_EXAMPLE_SHADERS`, and committed: SPIR-V, MSL and DXIL.
  - Nothing compiles shaders at runtime.
- **Library additions are small and general:**
  - a `Crosshair` HUD widget;
  - `wb_add_app(... ASSETS <dir>)`, which packages files into the desktop build directory, the APK and the iOS bundle;
  - `sdl3::readFile`'s fallback to the executable's directory for relative paths on desktop;
  - the three 3f carry-over fixes.

**Tech Stack:** As 3f:
- the C++26 common subset, CMake 4.4, Ninja, doctest 2.4.12;
- Vulkan-Headers `vulkan-sdk-1.4.363.0` and the Vulkan 1.1 floor;
- SDL 3.4.18 (pinned), with lavapipe and the validation layer in CI;
- NDK r30, Gradle (`platform/android`), Xcode (iOS simulator, iOS 15).

The shader tools are the pinned ones in `tools/compile_shaders.cmake`: glslang, SPIRV-Cross and DXC. No new dependency.

**Spec:** `docs/superpowers/specs/2026-10-31-layer3-game-kit-design.md`. This plan implements:
- §2 goal 10 in full;
- §6 "3g … plus the guides";
- §2 goal 8's "crosshair" (the one screen-anchored piece 3f did not ship);
- §7's open follow-up "theme assets packaged into the APK or bundle, mobile theme loading unverified on a device";
- §4's anti-goals, for the example as a whole: no lag, no blur, effects on both renderers and on mobile, and no forced frame structure;
- §8:
  - "a screen push with an animated transition never relayouts more than the screens involved", for the game's own screens;
  - zero steady-state allocation for the game HUD;
  - the three checkers.

**Depends on** 3f, merged to `main` (d8980cd, CI green). The branch is `layer3g`.

## Global Constraints

- **Inherited from 3f's Global Constraints** (verbatim in intent):
  - the C++26 subset;
  - the library bans: `std::filesystem`, `std::format`, `std::regex`, float `from_chars`/`to_chars`, `atomic::wait`, `barrier`/`latch`, `std::expected`, `std::span::at`, and any C++23 library feature missing from the NDK's or Apple's libc++;
  - MIT; ASCII-only public headers; `-Werror`;
  - doctest test names contain no `;`; no enumerator is named `None`;
  - every new target calls `wb_set_warnings`;
  - module boundaries:
    - core stays GPU-free and OS-free;
    - SDL code stays in `wb::sdl3`;
    - Vulkan code stays in `wb::vulkan`;
    - in the example, only `host/` touches SDL, SDL_GPU or Vulkan, and `core/` links `widgetbox::core` alone;
  - bounds are counted, never wall-clock. All game motion comes from `update(dt)` with an injectable dt.
- **Android:**
  - Android testing runs only through `cmake -DJOB=android -P tools/ci/run.cmake` on the isolated test emulator.
  - Never run a bare adb. Never touch emulator-5554, emulator-5556 or device 3B15AB00E3K00000. Never move, rename or delete an AVD.
  - Never push or trigger a workflow.
- **MSVC is CI-only. Use these local proxies:**
  - GCC `-Wshadow` must be clean.
  - No local may be named after a member, whether inherited or of an enclosing class. Never name a local `focused`, `blurred`, `destroyed`, `pressed`, `released`, `held`, `moved`, `scrolled`, `left` or `backRequested` inside `Widget` subclasses.
  - Public float fields that take literals are plain `float`.
  - No implicit narrowing: `static_cast` where float meets int, and where 64 bits meet 32 bits (C4244/C4267).
  - No `%zu`. Cast to `unsigned long long` and use `%llu`.
  - A target calling `std::getenv` uses `SDL_getenv` or gets `_CRT_SECURE_NO_WARNINGS`.
- **Older Clang:** CI's `linux-min-clang20` and `linux-nocode` jobs reject a range-for over a member of a temporary (`for (x : make().at(0))`, `-Wdangling-gsl`), which local Clang 23 accepts. Bind the temporary to a named local first.
- **The distro-SDL lesson:** the `lavapipe` CI job builds against Ubuntu's SDL 3.4.2. Use no SDL symbol newer than 3.4.2, or guard it with `SDL_VERSION_ATLEAST(3, 4, 3)`.
- **Existing behaviour is the default.**
  - Every existing test passes unchanged, and existing layout and paint stay byte-identical.
  - The one exception is Task 1's carry-overs, which change behaviour only after a throwing slot, and only for a focusable Circle minimap.
  - `sdl3::readFile`'s fallback applies only to a relative path the working directory does not have.
- **No binary assets without a licence.** Every texture the example uses is generated in code at startup: panels, buttons, item icons, the coin flipbook, the minimap map. The only files the example ships are its `.wbtheme` and its compiled shaders.
- **Shaders:**
  - `examples/game_ui/shaders/*.vert|frag` are compiled only by `cmake -P tools/compile_shaders.cmake`, into `examples/game_ui/assets/shaders/` (`.spv`, `.msl`, `.dxil`), and the outputs are committed.
  - The `shaders` job's `CHECK=ON` covers them. The `macos` job's Metal compile includes them.
  - Every pipeline is built at startup or at swapchain or format creation, never during a frame that first draws with it.
- **Nothing allocates per steady-state frame** in the game HUD, measured with 3a's convention: 30 warm-up frames, then 120 measured frames, with the warm-up extended as in 3f where glyph first-shapes need it.
  - This covers the world update, the `SceneFrame` build, anchor reprojection, transient spawns within capacity, and HUD paint.
  - Growth may allocate: a new chat line, a new lobby refresh, opening a screen.
- **Lifetime:**
  - Every widget pointer the example stores is owned through the widget tree, or watched through `destroyed`.
  - Screens popped by quit-to-menu are destroyed or reused, never left dangling in the anchor layer, the transient layer or `GameUi`.
- **Builds and verification** (3b to 3f rules):
  - Confirm that `cmake --build <dir>` exited 0 before trusting ctest.
  - Use `--no-tests=error`.
  - Send sanitizer and GPU output to a log, and check `echo $?`, `grep -c "runtime error"`, and for TSan `grep -c "WARNING: ThreadSanitizer"`.
  - Local jobs: `cmake -DJOB=<default|shaders|nocode|tsan|libcxx|lavapipe|android> -P tools/ci/run.cmake`. For gcc-15, add `-DCC=gcc-15 -DCXX=g++-15 -DBUILD_DIR=build-ci-gcc15`. Run lavapipe with `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/radeon_icd.json` (RADV).
  - Report anything not run as **not run**.
  - Iterate in `build-ci-default` (the default job's directory), never in another job's.
  - The game tests: `build-ci-default/examples/widgetbox_game_ui_tests -sf="*<file>.cpp"`.

## Review Focus

1. **Android background and resume on both renderers, mid-game.**
   - Cases: HOME pressed while the HUD is live, while a screen transition is running, and while the pause menu's backdrop blur is up.
   - Expected:
     - on return, the same screen shows with the same focus;
     - the scene pipeline, depth buffer and offscreen scene image are rebuilt only if the surface size changed;
     - no WidgetBox texture is re-created (Vulkan);
     - the game clock does not jump: a resume dt is clamped to 0.1 s.
   - Tests:
     - Task 11: the Android `game` smoke mode presses HOME during the tour and waits for `game-ui resumed screen=<name> focus=<name>` on both renderers;
     - Task 7: the core test "a dt spike after resume is clamped".
2. **Resize and rotation keep everything crisp.**
   - Cases: the window resized mid-tour; on Android, rotation.
   - Expected:
     - the depth buffer and the offscreen scene image are re-created at the new pixel size, never stretched;
     - the projector uses the new viewport, so anchors stay on their cubes;
     - the UI relayouts once.
   - Tests:
     - Tasks 9 and 10: the desktop tour resizes the window to 1100×700, then checks `scene image == window pixel size` and that the anchor of enemy 0 lies within 1 px of `Camera::project(enemy 0)`, logging `game-ui resized ok`;
     - Task 4: "the projector follows a viewport change".
3. **Who owns input: the game or the UI.**
   - Cases:
     - with a menu, pause or chat open, the stick, WASD and the fire button do not move or fire;
     - while the HUD is live, the D-pad does not move an invisible focus;
     - typing "w" into chat never moves the player;
     - the touch stick and a tap on a HUD button at once.
   - Expected: game input flows only while the HUD is the top screen and chat is closed; UI navigation flows otherwise.
   - Tests (Task 8): "menus and chat swallow game input" and "the HUD takes no UI focus".
4. **Switching device mid-screen.**
   - Cases: the pad used, then touch, then the keyboard, in a menu and in the HUD.
   - Expected:
     - the prompts switch live;
     - the touch controls show only while touch is the active family;
     - under the phone preset every menu target meets the preset's minimum target size.
   - Tests (Task 8): "touch controls follow the input family" and "every menu target meets the phone minimum size".
5. **Repeated play sessions leak nothing.**
   - Case: 50 cycles of main menu → play → pause → quit to menu.
   - Expected:
     - the widget count, the anchor count, the transient pool size and the texture count return to the same values each cycle;
     - ASan and LSan stay clean;
     - no destroyed HUD widget is referenced.
   - Tests (Task 8): "fifty play sessions leave no growth".

---

## Decisions

### The example's structure (all tasks)

Every file below is under `examples/game_ui/`.

| Path | Role |
|---|---|
| `core/math.hpp`, `core/math.cpp` | `Mat4` (column-major), `perspectiveVk(fovY, aspect, near, far)` (Vulkan clip space: y down, z 0..1; SDL_GPU uses the same convention), `lookAt`, `Camera`, and `projectPoint(const Mat4&, Vec3, Size) -> std::optional<wb::Projection>` |
| `core/world.hpp`, `core/world.cpp` | `GameWorld`: a deterministic, seeded simulation. It holds the player, 6 enemies, a quest objective, the terminal pose, health, shield, stamina, ammo, score and a damage-event ring, and is updated by `update(float dt, const PlayerInput&)` |
| `core/scene.hpp`, `core/scene.cpp` | `SceneMesh` (static geometry: ground grid, crates, pillars; unit cube; terminal quad) and `SceneFrame` (a fixed-capacity draw list rebuilt each frame: mesh range, model matrix, tint) |
| `core/textures.hpp`, `core/textures.cpp` | Procedural RGBA images and `GameTextures`, the TextureResolver that names them: `game/panel`, `game/button`, `game/button-focus`, `game/slot`, `game/items` (an 8-icon atlas), `game/coin` (an 8-frame flipbook), `game/map` |
| `core/lobby.hpp`, `core/lobby.cpp` | `LobbyModel`: 40 fake servers (name, map, mode, players/max, ping, region), seeded, refreshable |
| `core/game_ui.hpp`, `core/game_ui.cpp` | `GameUi`: owns the `ScreenStack` and screens, applies the theme, maps input to the game, and drives the scripted tour |
| `core/screens/*.hpp/.cpp` | `MainMenu`, `SettingsScreen`, `PauseMenu`, `InventoryScreen`, `LobbyScreen`, `ChatPanel`, `HudScreen` |
| `assets/game_ui.wbtheme` | The game's theme: skins, animations, triggers and effects. `assets/` is the app's `ASSETS` directory (Task 3). The theme is loaded through `sdl3::readFile("game_ui.wbtheme")` on every platform. Tests read `WB_EXAMPLES_DIR "/game_ui/assets/game_ui.wbtheme"` |
| `shaders/scene_common.glsl`, `scene_sdl.vert`, `scene_vk.vert`, `scene.frag`, `scene_tex_sdl.frag`, `scene_tex_vk.frag` | Scene shaders, with one file per renderer where the binding model differs. SDL_GPU puts vertex uniforms in set 1 and fragment samplers in set 2; the Vulkan host uses set 0: binding 0 is a dynamic uniform buffer, binding 1 the terminal sampler. Compiled output goes to `assets/shaders/` |
| `host/options.hpp`, `host/main.cpp` | Flags: `--vulkan`, `--headless`, `--tour`, `--frames <n>`, `--exit`. On Android they also come from the `wb_args` intent extra; on iOS, from the environment variable `WB_GAME_UI_ARGS` |
| `host/scene_sdl3.cpp`, `host/host_sdl3.cpp` | The SDL3 host |
| `host/scene_vulkan.cpp`, `host/host_vulkan.cpp` | The Vulkan host |
| `host/host_headless.cpp` | No GPU: Context paint only. Used when `--headless`, or when no GPU device can be created |

- **Ruling: the core is a library with its own test target.** Example code is otherwise checked only by a smoke run. This example is large enough that its behaviour (input ownership, flows, leaks) needs real tests.
  - `widgetbox_game_ui_tests`'s sources are `tests/examples/game_ui/*.cpp`.
  - The target is defined in `examples/CMakeLists.txt` under `WIDGETBOX_BUILD_TESTS`, and reuses `tests/common` (`test_support.hpp`, the counting allocator used by `widgetbox_alloc_tests`).
  - Its alloc cases live in a second target, `widgetbox_game_ui_alloc_tests`, exactly as the core and alloc test targets are split.

### The frame on each host (Tasks 9 and 10)

- **SDL3** (`embedding-sdl3.md` §2 order):
  1. `ctx.update(dt)`, then `ctx.prepareFrame()`.
  2. Acquire `cmd`.
  3. The terminal pass: `renderer.setTarget(terminalWindow, {terminalTex, …, clear = true})`.
  4. The scene pass into the offscreen `sceneColor` texture, which has the window's pixel size and is sampled by the terminal quad.
  5. A blit of `sceneColor` to the swapchain.
  6. `setTarget(mainWindow, {swapchain, …, clear = false, sceneTexture = sceneColor})`.
  7. `ctx.render()`, then submit.

  The terminal is rendered by WidgetBox before the scene pass, in the same `render()`. So the scene samples last frame's terminal image. **Ruling:** that one-frame lag is accepted and documented, and is the usual shape for in-world screens.
- **Vulkan** (`vulkan.md` §3, §7, §8):
  1. `ctx.update(dt)`, `ctx.render()`, then `frame = renderer.takeFrame()`.
  2. Record:
     - `renderer.prepare(frame, cmd, slot, PrepareInfo{.scenes = {{mainWindow, sceneView, extent}}})`, with the scene of frame N−1 in `SHADER_READ_ONLY_OPTIMAL`;
     - `renderer.renderToImage(frame, terminalWindow, cmd, terminalTarget)`;
     - the scene pass into `sceneColor`, with the depth buffer;
     - the main pass on the swapchain image: a full-screen blit of `sceneColor`, then `renderer.draw(frame, mainWindow, cmd, …)`.
  3. Submit and present.
  - **Ruling:** backdrop blur sees the previous frame's scene. It is invisible at 60 fps and needs no extra pass. The guide states it.
  - The terminal image is registered once with `registerExternal`, and the scene samples it as a texture of its own.
- **Ray input to the terminal:**
  - The host turns a pointer press over the main window into a ray with `Camera::rayThrough(screenPoint, viewport)`.
  - `GameWorld::hitTerminal(ray) -> std::optional<wb::Vec2>` returns the hit's uv.
  - `GameUi::routeTerminalPointer` calls `WorldScreen::pointerMove` and `pointerButton` with it.
  - A press the terminal takes is not passed to the main window (the host's own hit test, as `hud.md` §6 documents).

### Input ownership (Task 8)

- **The game reads input only while the HUD is the top screen and chat is closed.** `GameUi::gameInputActive()` is that predicate.
- `PlayerInput` comes from three places:
  - a `HudScreen` key handler for WASD, Space and the left mouse button;
  - the stick, read through `Context` gamepad state for any pad, including `kVirtualGamepadId` (touch controls);
  - commands bound with `CommandRegistry::bindButton`: Start → pause, Back or View → inventory, Y or T → chat, RT or A → fire.

  A command runs only when `gameInputActive()` is true, except pause and inventory, which open their screens from the HUD.
- **The HUD has no focusable widget.** Its `WorldScreen` terminal takes focus only through `enterFocus()`: pad X near the terminal, or a terminal click. Back leaves it.
- **Chat:**
  - Opening chat focuses its `TextField`. Enter sends and closes; Escape or B closes.
  - While it is open, `gameInputActive()` is false.

### Screens, skins, animation and effects (Tasks 6–8)

| Screen | Contents | Skin, animation and effect used |
|---|---|---|
| Main menu | Title, Play, Lobby, Settings, Quit, and a prompt bar | Title: `Shine` sweep, looping. Buttons: `game/button` nine-slice, state skins, `Glow` on focus, staggered slide-in on appear (theme `@animation`). The coin flipbook beside "Play" |
| Lobby | Filter `TextField`, region `Dropdown`, a sortable `TableView` (name, map, mode, players, ping), Refresh, Join, Back | `game/panel` skin. Rows fade in on refresh. Ping cells tinted by value (theme rule on a part tag). Join → a loading screen with a `ProgressBar` → HUD |
| Settings | `TabView` (Video, Audio, Controls): scale-preset `Dropdown` (desktop, TV, handheld, phone, applied live), a UI-scale `Slider`, volume `Slider`s, a fullscreen `Checkbox`, an invert-Y `Checkbox`, binding rows showing `ButtonPrompt`s | LB/RB switch tabs; `Desaturate` on disabled rows |
| Pause | Resume, Inventory, Settings, Quit to menu | `BackdropBlur` over the scene, scale-pop on appear |
| Inventory | `GridView` of 24 slots with item icons from `game/items`; 4 equip slots; a detail panel with a tooltip | Drag-drop between slots and to equip, with the pad (A picks up, A drops); `Outline` on the held item; `Dissolve` when an item is dropped to the bin |
| Chat | Read-only `TextEdit` log (capped at 200 lines) and a `TextField`; bots post a line every 4 s of game time while in game | Panel fades to 40 % alpha 5 s after the last message |
| HUD | Health `ValueBar` (lagging), shield and stamina bars, ammo and score `Counter`s, `Minimap` (Circle, rotating, `game/map`, enemy and quest markers), `Compass` (quest marker), `Crosshair` (spread follows movement, hit marker on hit), `WorldAnchorLayer` (6 enemy name plates with mini health bars; quest marker in Edge mode), `TransientLayer` damage numbers, `TouchControls` (stick, Fire, Jump), prompt bar, terminal `WorldScreen` | `Wobble` on the health bar below 25 %; `ScalePulse` on the ammo counter when it is low |

### The tour (Tasks 8–12)

`--tour` runs a scripted, frame-driven walkthrough that injects input through the same queues the platform uses. It logs one line per step:
```
game-ui-ready renderer=<sdl3|vulkan|headless>
game-tour menu
game-tour lobby sorted=ping
game-tour joined
game-tour hud anchors=7 live=<n>
game-tour fired hits=<n>
game-tour chat sent
game-tour pause blur
game-tour inventory moved
game-tour settings preset=phone
game-tour terminal clicked
game-tour resized ok          (hosts with a window only; the headless smoke's regex omits it)
game-tour quit-to-menu
game-ui-exit code=0
```
- Any failed check logs `game-ui-check-failed <step> <why>` and exits 1.
- The desktop smoke regex is one ordered PASS pattern over these markers, as `hud_demo`'s is.
- The FAIL regex is: `game-ui-check-failed|\.wbtheme(:L:C)?: (error|warning):|ThreadSanitizer|AddressSanitizer|LeakSanitizer|runtime error|Validation Error`.

### 3f carry-overs (Task 1)

From the 3f final re-review (the notes, "From Layer 3f"):
- if an `inputRedirectChanged` slot throws during `WorldScreen::enterFocus()` outside a dispatch, the content is still focused;
- `leaveFocus()` is hardened in the same way: focus is cleared and `left` fires even if a slot throws;
- a focusable Circle minimap paints its focus ring;
- the `minimap.hpp` paint comment gets the centre-inside marker wording.

**Ruling:** compass label font inheritance and `Signal::emit` stopping at the first throwing slot stay follow-ups. Both are theme-wide or library-wide changes outside 3g.

---

## File Structure

- **Create:**
  - `include/widgetbox/crosshair.hpp`, `src/core/crosshair.cpp`, `tests/core/test_crosshair.cpp`
  - `examples/game_ui/…` (the table above)
  - `tests/examples/game_ui/test_*.cpp`, `tests/examples/game_ui/alloc_*.cpp`
  - `docs/guides/game-ui.md`
  - `tests/mobile/assets/smoke_asset.txt`
- **Modify:**
  - `include/widgetbox/world_screen.hpp`, `src/core/world_screen.cpp`, `src/core/minimap.cpp`, `include/widgetbox/minimap.hpp` (Task 1)
  - `include/widgetbox/widgets.hpp` (include `crosshair.hpp`), `src/core/themes_builtin.cpp`, `examples/theme_switcher/themes/widgets.wbtheme` (Task 2)
  - `cmake/WidgetBoxApp.cmake`, `src/sdl3/` (`readFile`), `platform/android/app/build.gradle`, `tests/mobile/CMakeLists.txt`, `tests/mobile/smoke_app.cpp`, `tools/mobile/android_smoke.sh`, `tools/mobile/ios_smoke.sh` (Task 3)
  - `cmake/WidgetBoxShaderList.cmake`, `tools/compile_shaders.cmake`, `tools/ci/run.cmake` (`macos` MSL glob) (Task 5)
  - `examples/CMakeLists.txt` (Tasks 4, 9, 10, 11)
  - `tools/ci/run.cmake` (the Android and iOS app lists), `.github/workflows/ci.yml` only if a job's artefact list needs it (Task 11)
  - `README.md`, `docs/guides/mobile.md`, `docs/guides/hud.md`, `docs/superpowers/notes/2026-10-21-layer1a-followups.md` (Task 12)

---

### Task 1: 3f carry-overs

**Files:**
- Modify: `src/core/world_screen.cpp`, `include/widgetbox/world_screen.hpp`, `src/core/minimap.cpp`, `include/widgetbox/minimap.hpp`
- Test: `tests/core/test_world_screen.cpp`, `tests/core/test_minimap.cpp`

**Interfaces:** no signature changes.

- [ ] **Step 1: Write the failing tests**
  - In `test_world_screen.cpp`:
    - "a throwing redirect slot during enterFocus still focuses the content". A slot on `inputRedirectChanged` throws `std::runtime_error`. `CHECK_THROWS(screen.enterFocus())`. Then check:
      - `screen.hasFocus()`;
      - `ctx.inputRedirect() == &screen.window()`;
      - the screen window's focused widget is the first focusable button;
      - focus-visible is on.
    - "a throwing redirect slot during leaveFocus still leaves". After `enterFocus()`, connect a throwing slot, then `CHECK_THROWS(screen.leaveFocus())`. Then check:
      - `!screen.hasFocus()`;
      - `ctx.inputRedirect() == nullptr`;
      - the `left` count is 1;
      - the screen window has no focused widget.
  - In `test_minimap.cpp`: "a focusable Circle minimap paints a focus ring". `setFocusPolicy(Strong)`, `focus()`, then focus-visible. The paint holds the same focus-ring commands a Rect minimap of the same size emits (compare each command's kind and rect).
- [ ] **Step 2: Run them and see them fail:** `build-ci-default/tests/widgetbox_core_tests -sf="*test_world_screen.cpp"` and `-sf="*test_minimap.cpp"`.
- [ ] **Step 3: Implement.**
  - `enterFocus` does its focus work (`setFocusVisible`, `root_->enterFocus()`) before `redirectInput`. `leaveFocus` does its clearing and `left` before it too. So a rethrow from `redirectInput` comes after the state is consistent.
  - `Minimap::paint`, in Circle shape, calls the same focus-ring helper `Widget::paint` uses.
  - Update the header comments: world_screen.hpp states the throw order; minimap.hpp step 3 says "a marker whose centre is outside is skipped (unless clampToEdge); one whose centre is inside may poke past the edge".
- [ ] **Step 4: Run the two files, then the default job:** `cmake -DJOB=default -P tools/ci/run.cmake`, exit 0.
- [ ] **Step 5: Commit** `fix(hud): world screen focus survives throwing redirect slots; Circle minimap focus ring`.

### Task 2: `Crosshair`

**Files:**
- Create: `include/widgetbox/crosshair.hpp`, `src/core/crosshair.cpp`, `tests/core/test_crosshair.cpp`
- Modify: `include/widgetbox/widgets.hpp`, `src/core/themes_builtin.cpp`, `examples/theme_switcher/themes/widgets.wbtheme`, `tests/core/test_theme_file_examples.cpp` (counts), `src/CMakeLists` source list if not globbed

**Interfaces:**
- Produces:
  ```cpp
  namespace wb {
  class Crosshair : public Widget {
  public:
      enum class Shape { Cross, Dot, CrossDot, Circle };
      Crosshair();
      Crosshair& setShape(Shape s);
      Crosshair& setArm(float length, float thickness);   // logical px; defaults 8 and 2
      Crosshair& setGap(float gap);                        // logical px at spread 0; default 4
      Crosshair& setSpread(float spread);                  // 0..1, eased toward over kSpreadSeconds
      Crosshair& setSpreadImmediate(float spread);
      Crosshair& setMaxSpreadGap(float gap);               // gap at spread 1; default 16
      void hitMarker();                                    // shows the X-shaped hit marker
      float displayedSpread() const;
      bool hitMarkerVisible() const;
      static constexpr float kSpreadSeconds = 0.08f, kHitMarkerSeconds = 0.25f;
  };
  }
  ```
- Theme parts: `Crosshair` (foreground `$text`), `Crosshair::hit` (foreground `$danger`, or the nearest existing danger token), `Crosshair::outline` (background `alpha(#000, 50%)`, a 1 px outline drawn under the arms for contrast).
- Preferred size: `2 * (maxSpreadGap + arm) + thickness`, square.

- [ ] **Step 1: Write the failing tests** in `test_crosshair.cpp`:
  - "arms are pixel-snapped at every scale". At dpi scales 1, 1.5, 2 and 3, each arm's solid rect has integer physical-pixel edges. An odd physical thickness is centred on a pixel centre of the widget's centre. The four arms are symmetric to within 0 physical px.
  - "spread eases toward its target and setSpreadImmediate jumps". `setSpread(1)`. After `update(kSpreadSeconds / 2)`, `displayedSpread()` is strictly between 0 and 1. After a further `kSpreadSeconds`, it is 1. The arm gap equals `maxSpreadGap`.
  - "the hit marker shows then expires". After `hitMarker()`, `hitMarkerVisible()` is true and the paint contains 4 diagonal quads in the `Crosshair::hit` colour. After `update(kHitMarkerSeconds + 0.01f)` it is false and the paint has none.
  - "a NaN or out-of-range spread is clamped". NaN is ignored (the value stays); -1 becomes 0; 2 becomes 1.
  - "an idle crosshair does not tick". With no easing and no marker, the widget requests no frames.
  - "each shape paints its parts": Dot is a single filled circle, Circle is a ring, and CrossDot is 4 arms plus a dot.
  - In `tests/alloc/`, "crosshair spread and hit marker allocate nothing per frame", using 3a's convention.
- [ ] **Step 2: Run and see them fail.**
- [ ] **Step 3: Implement** in `src/core/crosshair.cpp`.
  - Snap each arm in physical pixels with the painter's pixel-snapping helpers, as `ValueBar` and `Compass` do.
  - The outline is the arm rect grown by 1 physical px, drawn first.
  - Add the built-in rules and mirror them into `widgets.wbtheme`, then update the `test_theme_file_examples` counts.
- [ ] **Step 4: Run** the crosshair, theme and alloc tests, then the default job, exit 0.
- [ ] **Step 5: Commit** `feat(hud): Crosshair widget`.

### Task 3: App assets on every platform

**Files:**
- Modify: `cmake/WidgetBoxApp.cmake`, the `readFile` implementation in `src/sdl3/`, `include/widgetbox/sdl3.hpp` (comment), `platform/android/app/build.gradle`, `tests/mobile/CMakeLists.txt`, `tests/mobile/smoke_app.cpp`, `tools/mobile/android_smoke.sh`, `tools/mobile/ios_smoke.sh`
- Create: `tests/mobile/assets/smoke_asset.txt` (one line, `widgetbox asset ok`)
- Test: `tests/mobile/check_bundle_id.cmake` (argument parsing), the `mobile_smoke_desktop` ctest, the Android and iOS smokes

**Interfaces:**
- Produces:
  - `wb_add_app(<target> SOURCES … [ASSETS <dir>] …)`. The files under `<dir>`, keeping relative paths, are reachable from the app by relative path through `sdl3::readFile` and `App::loadTheme`:
    - **Desktop:** a POST_BUILD copy into `$<TARGET_FILE_DIR:target>`.
    - **iOS:** each file is added as a source with `MACOSX_PACKAGE_LOCATION Resources/<relative dir>`.
    - **Android:** the target records `<dir>` in its `WB_APP_ASSETS` target property. The Gradle `wbApps` map declares each app's assets directory, which is added to `sourceSets.main.assets.srcDirs`.
  - **Ruling:** on Android the Gradle map, not CMake, is the source of truth. Gradle merges assets before the native build runs, so CMake cannot feed it. `mobile.md` documents the line an outside project adds.
  - `sdl3::readFile(relative)`: on desktop, if the working-directory read fails, it tries `SDL_GetBasePath() + relative`. Absolute paths, Android and iOS are unchanged.

- [ ] **Step 1: Write the failing checks.**
  - `smoke_app.cpp` reads `smoke_asset.txt` with `sdl3::readFile` and logs `WB_SMOKE asset ok bytes=<n>`, or `WB_SMOKE asset missing`.
  - `widgetbox_mobile_smoke` gets `ASSETS ${CMAKE_CURRENT_SOURCE_DIR}/assets`.
  - `run_desktop_smoke.cmake` requires the `asset ok` line, and the ctest gets `WORKING_DIRECTORY` set to a fresh `${CMAKE_CURRENT_BINARY_DIR}/cwd`, so only the base-path fallback can find the file.
  - `android_smoke.sh` and `ios_smoke.sh` (mode `smoke`) wait for `WB_SMOKE asset ok`, and fail on `asset missing`.
  - `check_bundle_id.cmake` (or a sibling script) checks that an `ASSETS` path that does not exist is a configure error naming the target.
- [ ] **Step 2: Run `mobile_smoke_desktop` and see it fail** with `asset missing`.
- [ ] **Step 3: Implement** the `ASSETS` handling, the `readFile` fallback and the Gradle map entry. The `widgetbox_mobile_smoke` entry gets `assets: 'tests/mobile/assets'`.
- [ ] **Step 4: Verify.**
  - `mobile_smoke_desktop` passes.
  - Run the default job.
  - Run `cmake -DJOB=android -P tools/ci/run.cmake` and check that the smoke log contains `asset ok bytes=19`.
  - iOS is CI-only, so report it as **not run** locally.
- [ ] **Step 5: Commit** `feat(app): wb_add_app ASSETS for desktop, Android and iOS; readFile falls back to the base path`.

### Task 4: The game core (math, world, scene, lobby, test target)

**Files:**
- Create: `examples/game_ui/core/{math,world,scene,lobby}.{hpp,cpp}`, `tests/examples/game_ui/test_math.cpp`, `test_world.cpp`, `test_scene.cpp`, `test_lobby.cpp`
- Modify: `examples/CMakeLists.txt` (the `widgetbox_game_ui_core` library and the `widgetbox_game_ui_tests` target, with `WB_EXAMPLES_DIR`)

**Interfaces:**
- Produces (namespace `game`):
  ```cpp
  struct Mat4 { float m[16]; static Mat4 identity(); };      // column-major
  Mat4 operator*(const Mat4&, const Mat4&);
  Mat4 perspectiveVk(float fovYRadians, float aspect, float nearZ, float farZ);
  Mat4 lookAt(wb::Vec3 eye, wb::Vec3 target, wb::Vec3 up);
  Mat4 translate(wb::Vec3), rotateY(float), scale(wb::Vec3);
  struct Ray { wb::Vec3 origin, dir; };
  struct Camera {
      wb::Vec3 position{0, 6, 10}; float yaw = 0, pitch = -0.45f, fovY = 1.0472f, nearZ = 0.1f, farZ = 200.f;
      Mat4 view() const; Mat4 proj(wb::Size viewport) const; Mat4 viewProj(wb::Size viewport) const;
      Ray rayThrough(wb::Vec2 screen, wb::Size viewport) const;
  };
  std::optional<wb::Projection> projectPoint(const Mat4& viewProj, wb::Vec3 p, wb::Size viewport);
  wb::WorldProjector makeProjector(const Camera& cam, std::function<wb::Size()> viewport);

  struct PlayerInput { wb::Vec2 move; float turn = 0; bool fire = false, jump = false; };
  struct Enemy { int id; std::string name; wb::Vec3 pos; float health = 100; bool alive = true; };
  struct DamageEvent { int enemyId; int amount; wb::Vec3 pos; };
  class GameWorld {
  public:
      explicit GameWorld(std::uint32_t seed = 7);
      void update(float dt, const PlayerInput& in);        // dt clamped to kMaxDt = 0.1f
      const Camera& camera() const; Camera& camera();
      std::span<const Enemy> enemies() const;
      wb::Vec3 questPos() const; wb::Vec3 terminalPos() const;
      float health() const, shield() const, stamina() const; int ammo() const; int score() const;
      float playerHeading() const;                          // radians, 0 = north (-z), clockwise
      std::span<const DamageEvent> drainDamage();           // events since the last drain; fixed ring of 64
      std::optional<wb::Vec2> hitTerminal(const Ray& r) const; // uv in [0,1]^2
      void damagePlayer(float amount); void reset();
  };
  struct SceneVertex { float pos[3], normal[3], color[4], uv[2]; };
  struct MeshRange { std::uint32_t firstIndex, indexCount; };
  struct SceneMesh { std::vector<SceneVertex> vertices; std::vector<std::uint32_t> indices;
                     MeshRange ground, crates, pillars, cube, terminalQuad; };
  SceneMesh buildSceneMesh(const GameWorld&);
  struct SceneDraw { MeshRange range; Mat4 model; float tint[4]; bool textured; };
  class SceneFrame { public: static constexpr std::size_t kCapacity = 64;
      void build(const GameWorld&, const SceneMesh&, wb::Size viewport);  // no allocation
      std::span<const SceneDraw> draws() const; Mat4 viewProj; wb::Vec3 lightDir; };
  struct ServerRow { std::string name, map, mode, region; int players, maxPlayers, ping; };
  class LobbyModel { public: explicit LobbyModel(std::uint32_t seed = 11);
      std::span<const ServerRow> rows() const; void refresh(); };
  }
  ```
- The world layout is a 40×40 m ground with 10 crates and 4 pillars. The 6 enemies walk circles of radius 3 to 8 m around fixed centres, at 1 to 2 rad/s, named `Raider 1`…`Raider 6`. The quest is at (12, 0, -14) and the terminal at (-6, 1.5, -4), facing +z, 2×1.25 m.

- [ ] **Step 1: Write the failing tests.**
  - `test_math`:
    - "projectPoint matches the matrix and marks behind". A point in front at the viewport centre maps to (w/2, h/2). A point behind the camera gives `behind == true`.
    - "the projector follows a viewport change". Same point; the viewport changes from 800×600 to 1100×700; the screen position scales accordingly. This is Review Focus 2.
    - "rayThrough inverts projectPoint": for 20 random points, re-projecting `origin + dir * t` hits the input within 1e-3 px.
  - `test_world`:
    - "the world is deterministic": two worlds with seed 7, 600 updates of 1/60, give identical enemy positions.
    - "fire hits the enemy under the crosshair and emits one damage event". Place an enemy on the camera axis, fire. Check one `DamageEvent` and a lower health, and that an enemy killed by repeated fire sets `alive = false` and raises `score`.
    - "a dt spike after resume is clamped": `update(5.f, {})` moves enemies as much as `update(0.1f, {})`. This is Review Focus 1.
    - "hitTerminal returns uv for a ray through the quad and nullopt beside it".
  - `test_scene`:
    - "the mesh has the documented ranges";
    - "SceneFrame holds every visible object within capacity and allocates nothing after the first build" (a counting-allocator check, in the alloc target).
  - `test_lobby`: "40 seeded rows, refresh changes pings but keeps names".
- [ ] **Step 2: Run and see them fail** (link errors, then assertions).
- [ ] **Step 3: Implement.** Plain math; `std::mt19937` seeded once and never per frame.
- [ ] **Step 4: Run** `build-ci-default/examples/widgetbox_game_ui_tests` until it passes, then the default job.
- [ ] **Step 5: Commit** `feat(example): game_ui core: camera, world, scene mesh, lobby model`.

### Task 5: Example shaders

**Files:**
- Create: `examples/game_ui/shaders/{scene_common.glsl, scene_sdl.vert, scene_vk.vert, scene.frag, scene_tex_sdl.frag, scene_tex_vk.frag}` and the compiled outputs in `examples/game_ui/assets/shaders/*`
- Modify: `cmake/WidgetBoxShaderList.cmake` (new list `WB_EXAMPLE_SHADERS`), `tools/compile_shaders.cmake` (third stage), `tools/ci/run.cmake` (the `macos` MSL glob adds `examples/game_ui/assets/shaders/*.msl`)

**Interfaces:**
- Vertex input: `SceneVertex`'s layout, at locations 0 to 3: pos, normal, color, uv.
- Uniforms: `{ mat4 viewProj; mat4 model; vec4 tint; vec4 lightDir; }`, 160 bytes.
  - SDL: `layout(set = 1, binding = 0) uniform`.
  - Vulkan: `layout(set = 0, binding = 0) uniform`, a `UNIFORM_BUFFER_DYNAMIC` with one 256-byte-aligned entry per draw. The textured fragment shader samples set 0, binding 1. **Ruling:** not push constants. The 160-byte block exceeds Vulkan 1.1's guaranteed 128 bytes.
- Output: sRGB-encoded colour. Lambert lighting with ambient 0.35 is computed in linear space and encoded before writing, so the scene matches the UI's sRGB-encoded contract on a UNORM target.

- [ ] **Step 1:** Add the stage and run `cmake -P tools/compile_shaders.cmake`. The outputs appear: 6 sources give 5 compiled stages (the `.glsl` is include-only), × 3 formats.
- [ ] **Step 2:** `cmake -DCHECK=ON -P tools/compile_shaders.cmake` passes, and `cmake -DJOB=shaders -P tools/ci/run.cmake` exits 0.
- [ ] **Step 3:** Use `spirv-val` (from the tool build) on each `.spv` and `spirv-cross --reflect` to confirm the bindings match the table above. Record the reflection summary in the report.
- [ ] **Step 4: Commit** `feat(example): game_ui scene shaders (SPIR-V, MSL, DXIL)`.

### Task 6: Theme and procedural textures

**Files:**
- Create: `examples/game_ui/core/textures.{hpp,cpp}`, `examples/game_ui/assets/game_ui.wbtheme`, `tests/examples/game_ui/test_theme.cpp`

**Interfaces:**
- Produces:
  ```cpp
  namespace game {
  struct GameTextures {
      static GameTextures create(wb::Context& ctx, const GameWorld& world);  // generates and uploads
      wb::TextureResolver resolver() const;  // "game/panel", "game/button", "game/button-focus",
                                             // "game/slot", "game/items", "game/coin", "game/map"
      wb::TextureId map() const; wb::TextureId items() const; wb::Rect itemUv(int index) const; // 8 items
      wb::Rect mapWorldRect() const;         // the world rect game/map covers: {-20, -20, 40, 40}
  };
  }
  ```
- The images:
  - panel and button: 48×48 nine-slice, border 12, rounded, bevelled;
  - slot: 64×64;
  - items: a 256×32 atlas of 8 distinct 32×32 icons (sword, shield, potion, gem, key, scroll, bow, coin);
  - coin: a 256×32 flipbook of 8 frames at 12 fps, looping;
  - map: 256×256, a top-down view of the ground, crates and pillars from `GameWorld`'s layout.
- The theme:
  - defines `@animation`s: `menu-in` (a staggered slide from the left, 0.06 s apart), `pop-in` (scale 0.9 → 1 with a fade) and `rows-in` (fade);
  - triggers them on appear;
  - sets the effects listed in the Decisions table;
  - uses tags to pick the parts.

- [ ] **Step 1: Write the failing tests** in `test_theme.cpp`:
  - "the game theme parses with no warnings": parse `WB_EXAMPLES_DIR "/game_ui/assets/game_ui.wbtheme"` with the resolver, collect the diagnostics, and expect 0.
  - "every texture the theme names resolves": each `texture("…")` name the theme uses resolves to a valid id.
  - "the item atlas uvs tile the atlas": 8 rects, disjoint, covering [0,1]×[0,1].
  - "the map texture marks crates": the pixel at each crate's map-space centre differs from the ground colour.
- [ ] **Step 2: Run and see them fail.**
- [ ] **Step 3: Implement.** Generate the pixels in plain loops, and upload through the core's texture creation API (the one `skin_gallery` uses for its generated art).
- [ ] **Step 4: Run** the tests and the default job.
- [ ] **Step 5: Commit** `feat(example): game_ui theme, skins and procedural textures`.

### Task 7: Menu screens and the flow (main menu, lobby, settings, pause, loading)

**Files:**
- Create: `examples/game_ui/core/game_ui.{hpp,cpp}`, `core/screens/{main_menu,lobby_screen,settings_screen,pause_menu,loading_screen}.{hpp,cpp}`, `tests/examples/game_ui/test_flow.cpp`

**Interfaces:**
- Produces:
  ```cpp
  namespace game {
  enum class ScreenId { MainMenu, Lobby, Settings, Loading, Hud, Pause, Inventory };
  struct GameUiOptions { std::string_view themeText; bool tour = false; };
  class GameUi {
  public:
      GameUi(wb::Context& ctx, wb::Window& main, GameWorld& world, const GameUiOptions& opts);
      ~GameUi();
      void update(float dt);                     // world tick when gameInputActive(); tour step
      ScreenId top() const;
      bool gameInputActive() const;
      wb::Window* terminalWindow();              // null until Task 8
      bool routeTerminalPointer(std::optional<wb::Vec2> uv, bool down, bool up);
      void play(); void quitToMenu(); void openPause(); void openSettings(); void openLobby();
      int exitCode() const; bool finished() const; // set by Quit or the tour's end
      wb::Signal<ScreenId> screenChanged;
  };
  }
  ```
- Flows:
  - Main → Play → Loading (1.0 s of game time) → HUD.
  - Main → Lobby → Join → Loading → HUD.
  - HUD → Start or Escape → Pause.
  - Pause → Resume pops; Settings pushes; Quit to menu runs `popTo(main)` and `world.reset()`.
  - Main → Quit sets `finished()`.
  - Screen transitions are 3e `ScreenTransition` slides. Pause uses fade.
- Settings applies the scale preset live with `ctx.setScalePreset`, and keeps the user's UI-scale slider value through a preset change.

- [ ] **Step 1: Write the failing tests** in `test_flow.cpp`, each driven through the context's input queues, as `game_menu`'s self-check does:
  - "the pad walks main to lobby to hud": D-pad and A presses reach `ScreenId::Hud`, with `screenChanged` firing in order.
  - "back from settings restores the focused button": focus Settings on main, A, B, and `Settings` is focused again.
  - "pause opens over the hud and resume restores it": `top() == Hud` afterwards, and the world is not ticked while paused (an enemy's position is unchanged across 60 updates).
  - "a pause push relayouts only the pause screen": the 3f `measureCalls` counter grows only by the pause subtree's widget count during the transition's 30 frames.
  - "the lobby sorts by ping and filters by name": click the Ping header and the rows ascend; type "eu" in the filter and every visible row's name or region contains "eu", ignoring case.
  - "quit to menu resets the world".
- [ ] **Step 2: Run and see them fail.**
- [ ] **Step 3: Implement** the screens, styled through the theme's tags only: no colours in code.
- [ ] **Step 4: Run** the tests, then the default job.
- [ ] **Step 5: Commit** `feat(example): game_ui menus, lobby, settings, pause and flow`.

### Task 8: HUD, inventory, chat and input ownership

**Files:**
- Create: `core/screens/{hud_screen,inventory_screen,chat_panel}.{hpp,cpp}`, `tests/examples/game_ui/test_hud.cpp`, `test_inventory.cpp`, `test_chat.cpp`, `test_input.cpp`, `alloc_hud.cpp`
- Modify: `core/game_ui.{hpp,cpp}`

**Interfaces:**
- Consumes:
  - Task 2's `Crosshair`;
  - 3f's `WorldAnchorLayer`, `TransientLayer`, `Minimap`, `Compass`, `WorldScreen`;
  - 3e's `TouchControls`, `ButtonPrompt`, `CommandRegistry::bindButton`;
  - 3a's `ValueBar` and `Counter`.
- Produces:
  ```cpp
  class HudScreen : public wb::Widget { public:
      HudScreen(wb::Context&, GameWorld&, const GameTextures&);
      void sync(float dt);              // world -> bars, counters, minimap, compass, anchors (reproject), transients
      wb::WorldScreen& terminal();
      std::size_t anchorCount() const; std::size_t liveTransients() const; };
  class InventoryScreen : public wb::Widget { public:
      bool move(int fromSlot, int toSlot);          // also the drag-drop path
      int itemAt(int slot) const; };                // -1 empty; slots 0..23 bag, 24..27 equip
  class ChatPanel : public wb::Widget { public:
      void post(std::string_view who, std::string_view text);
      bool isOpen() const; void open(); void close();
      std::size_t lineCount() const; static constexpr std::size_t kMaxLines = 200; };
  ```
- The HUD's anchors are 6 enemy plates (Hide mode) plus the quest marker (Edge mode): 7 in all. Damage events become `spawnNumber(event.pos, amount)`.

- [ ] **Step 1: Write the failing tests.**
  - `test_hud`:
    - "the hud mirrors the world": health, ammo and score match after a hit; the minimap rotation equals the heading; the compass marker bearing points at the quest.
    - "name plates sit on their enemies": each plate's anchor point is within 1 px of `projectPoint(enemy.pos + up 1.2 m)`.
    - "the quest marker clamps to the edge when behind".
    - "a kill removes its plate and leaves 6 anchors".
    - "the health bar wobbles below 25 percent": the effects contain `Wobble` only while health < 25.
  - `test_input` (Review Focus 3 and 4):
    - "menus and chat swallow game input": in Pause, Settings and open chat, WASD, the stick, fire and typing "w" leave the player position, ammo and enemy health unchanged.
    - "the hud takes no UI focus": while the HUD is top, D-pad presses leave `window.focusedWidget() == nullptr`.
    - "touch controls follow the input family": a touch event makes them visible, a pad press hides them, and the prompt family follows.
    - "every menu target meets the phone minimum size": under `presets::phone()`, every focusable widget in each menu screen is at least the preset's `minTargetSize` on both axes.
    - "the terminal takes focus and back leaves it": a pad X within 3 m, or a terminal click through `routeTerminalPointer`, gives `terminal().hasFocus()`; B gives the HUD back, and game input resumes.
    - "fifty play sessions leave no growth" (Review Focus 5). Run 50 cycles of play → pause → quit to menu. After cycle 1, each cycle ends with the same `Context` widget count, `anchorCount() == 7` on the next play, the same transient capacity, and the same live texture count.
  - `test_inventory`:
    - "pad pick-up and drop moves an item";
    - "dropping onto an occupied slot swaps";
    - "equip slots accept only matching kinds": a sword into the shield slot is refused, and `move` returns false.
  - `test_chat`:
    - "chat caps at 200 lines";
    - "enter sends and closes";
    - "escape closes without sending";
    - "bots post every 4 seconds of game time only in game".
  - `alloc_hud` (the alloc target): "the live hud allocates nothing per frame". Warm up 30 frames plus one full enemy orbit. Then 120 frames of `world.update`, `SceneFrame::build`, `hud.sync` and `ctx.update` + paint, with damage events, must allocate 0 bytes.
- [ ] **Step 2: Run and see them fail.**
- [ ] **Step 3: Implement.** `GameUi` builds `PlayerInput` per Decisions "Input ownership", and wires commands with `bindButton`.
- [ ] **Step 4: Run** both test targets, then the default, nocode and tsan jobs, exit 0.
- [ ] **Step 5: Commit** `feat(example): game_ui hud, inventory, chat and input ownership`.

### Task 9: SDL3 host and headless host

**Files:**
- Create: `examples/game_ui/host/{options.hpp, main.cpp, host_sdl3.cpp, scene_sdl3.cpp, host_headless.cpp, tour.cpp}`
- Modify: `examples/CMakeLists.txt`. `widgetbox_game_ui` is `wb_add_app(widgetbox_game_ui … BUNDLE_ID org.widgetbox.gameui ASSETS ${CMAKE_CURRENT_SOURCE_DIR}/game_ui/assets)`, which holds the theme and `shaders/`. **Ruling:** shaders ship as assets, not embedded, so Android and iOS use the same `readFile` path.
- Add the smoke ctests:
  - `example_game_ui_smoke`: `--headless --tour --exit`, with no GPU label;
  - `example_game_ui_sdl3_smoke`: `--tour --exit`, with `SDL_VIDEODRIVER=offscreen`, `SKIP_RETURN_CODE 77`, `LABELS gpu` and `RESOURCE_LOCK gpu`.

  Both use Decisions "The tour"'s PASS and FAIL regexes.

**Interfaces:**
- `int runSdl3(const Options&)`, `int runHeadless(const Options&)` and `int runVulkan(const Options&)`; Task 10 provides the last. `main` picks one: `--headless` → headless; `--vulkan` → Vulkan, returning 77 when there is no device; otherwise SDL3. If SDL_GPU device creation fails, it logs `game-ui no-gpu` and returns 77 under `--exit`, or falls back to headless otherwise.
- `SceneRendererSdl3`:
  - `create(SDL_GPUDevice*, SDL_GPUTextureFormat swapFormat, const SceneMesh&)`;
  - `resize(w, h)`, which re-creates depth and `sceneColor` only when the size changed and counts recreations;
  - `record(cmd, const SceneFrame&, SDL_GPUTexture* terminalTex)`;
  - `sceneColor()`.

  The shader format is the one the device reports, from `SDL_GetGPUShaderFormats`: SPIRV, MSL or DXIL, loaded with `readFile("shaders/<name>.<ext>")`.

- [ ] **Step 1: Write the smoke tests** in `examples/CMakeLists.txt`, and see them fail (the target does not exist yet).
- [ ] **Step 2: Implement** `main`, the options, the tour (`tour.cpp`, which uses `GameUi`'s public API and the context's input queues) and both hosts, following Decisions "The frame on each host".
  - Lifecycle: an `SDL_AddEventWatch` sets a flag. The loop applies `ctx.suspend()` and `resume()`, and logs `game-ui resumed screen=<name> focus=<name>`.
  - Resize: the tour calls `SDL_SetWindowSize(window, 1100, 700)` and then checks Review Focus 2.
- [ ] **Step 3: Run** both smokes, the default job and the tsan job. Run the SDL3 smoke under ASan + UBSan (a `-DWB_SANITIZE=address,undefined` build in `build-ci-default`'s sibling `build-asan-game`) and expect 0 `runtime error` lines.
  - Open the window without `--exit` once and take a screenshot with the `run` skill, or describe it honestly if not possible. Check that the HUD is crisp over the scene.
- [ ] **Step 4: Commit** `feat(example): game_ui SDL3 and headless hosts, scripted tour`.

### Task 10: Vulkan host

**Files:**
- Create: `examples/game_ui/host/{host_vulkan.cpp, scene_vulkan.cpp}`
- Modify: `examples/CMakeLists.txt`. Link `widgetbox::vulkan` when the target exists (`WB_GAME_UI_VULKAN=1`, else 0, as `game_menu` does). Add the ctest `example_game_ui_vulkan_smoke`: `--vulkan --tour --exit`, `SKIP_RETURN_CODE 77`, `LABELS gpu`, `RESOURCE_LOCK gpu`, and the LSAN suppression under ASan, as the other `_vulkan_smoke`s have.

**Interfaces:**
- `wb::vulkan::Device::create` with `createSurface` from SDL, as `vulkan_smoke_app.cpp` does.
- The host's own swapchain and render pass follow `examples/vulkan_embedded/main.cpp`: dynamic rendering when present, otherwise a render pass. The renderer targets are declared at startup and at swapchain-format changes.
- `SceneRendererVk`:
  - `create(Device&, VkFormat colorFormat, const SceneMesh&, std::uint32_t framesInFlight)`;
  - `resize(VkExtent2D)`;
  - `record(cmd, slot, const SceneFrame&, VkImageView terminalView)`;
  - `sceneView()`.

  It uses a per-slot dynamic uniform ring sized `SceneFrame::kCapacity × 256 bytes`.
- The terminal is a host `VkImage` of 512×320, rendered by `renderToImage`, then sampled by the scene.
- Android lifecycle follows `vulkan.md` §11's order, adapted to the host's own swapchain.
  - Background: wait idle, destroy the swapchain and the surface, `ctx.suspend()`.
  - Foreground: create the surface and the swapchain, `ctx.resume()`.
  - The tour logs `game-ui resumed …` as Task 9 does.

- [ ] **Step 1: Add the smoke ctest** and see it fail.
- [ ] **Step 2: Implement.**
- [ ] **Step 3: Run.**
  - The `lavapipe` job with the RADV ICD: the Vulkan smoke passes with 0 `Validation Error` lines (the FAIL regex).
  - The default job.
  - The Vulkan smoke under ASan + UBSan, with 0 runtime errors.
  - On the local NVIDIA device, `--vulkan --tour --exit` passes (report the result; NVIDIA flakiness is the known 3b issue).
- [ ] **Step 4: Commit** `feat(example): game_ui Vulkan host with embedded prepare/draw, scene backdrop and in-world terminal`.

### Task 11: Android and iOS

**Files:**
- Modify:
  - `examples/CMakeLists.txt`: declare `widgetbox_game_ui` before the mobile `return()`. On Android it includes the Vulkan host. On iOS it does not: `WB_GAME_UI_VULKAN=0`, the user's ruling.
  - `platform/android/app/build.gradle`: a `wbApps` entry `widgetbox_game_ui` with `assets: 'examples/game_ui/assets'`.
  - `tools/ci/run.cmake`: build the APK. Run `android_smoke.sh <apk> org.widgetbox.gameui game` twice, once with `wb_args="--tour"` and once with `wb_args="--tour --vulkan"`. In the iOS block, build the target and run `ios_smoke.sh … game`.
  - `tools/mobile/android_smoke.sh`: mode `game`.
  - `tools/mobile/ios_smoke.sh`: mode `game`, with `WB_GAME_UI_ARGS="--headless --tour"`, since the iOS CI is headless.
- **Mode `game` (Android):**
  1. Wait for `game-ui-ready renderer=<sdl3|vulkan>`.
  2. Wait for `game-tour hud`.
  3. Send HOME, wait 2 s, bring the activity back.
  4. Wait for `game-ui resumed screen=Hud`.
  5. Wait for the remaining markers through `game-ui-exit code=0`.

  It fails at once on `game-ui-check-failed`, `WB_VK unavailable` or `validation`. The tour pauses its script while the app is in the background.
- **Rotation:** after the resume, the script rotates the emulator. The tour logs `game-tour resized ok` after the next size change. On Android, this replaces the desktop `SDL_SetWindowSize` step.

- [ ] **Step 1: Write the script modes and the run.cmake steps.**
- [ ] **Step 2: Run** `cmake -DJOB=android -P tools/ci/run.cmake`. It is the only permitted way to reach the emulator. Both game runs must pass, along with the existing hello, smoke and vulkan modes. Keep the log, and quote the marker lines in the report.
- [ ] **Step 3:** iOS is CI-only, so report it as **not run** locally. Check the Xcode-target CMake logic by configuring with `-DCMAKE_SYSTEM_NAME=iOS` only if the local toolchain allows. Otherwise report **not run**.
- [ ] **Step 4: Commit** `ci(mobile): game_ui on the Android emulator (SDL3 and Vulkan) and the iOS simulator (headless)`.

### Task 12: Guides, README and notes

**Files:**
- Create: `docs/guides/game-ui.md`
- Modify: `README.md`, `docs/guides/mobile.md`, `docs/guides/hud.md`, `docs/superpowers/notes/2026-10-21-layer1a-followups.md`

- [ ] **Step 1: Write `docs/guides/game-ui.md`.** It covers:
  1. the shape of a game UI on WidgetBox: one `ScreenStack`, a HUD screen, overlays;
  2. who owns input, game or UI, with the `gameInputActive()` rule and the code;
  3. embedding under your scene, with the per-frame order for each renderer, the one-frame lags and why they are fine;
  4. one camera for the scene and the HUD (`projectPoint` and `makeProjector`);
  5. the in-world terminal: render to texture and ray input;
  6. skins, animation and effects as theme data, with the game theme as a worked example;
  7. shipping assets with `wb_add_app ASSETS` on each platform;
  8. mobile: lifecycle, rotation, touch controls and presets;
  9. performance: what allocates and what is measured.

  Each section points to the example's file and line ranges, not pasted code, except short snippets.
- [ ] **Step 2: Update `README.md`:**
  - a "Layer 3g" section: what the example shows and how to run it (`widgetbox_game_ui`, `--vulkan`, `--tour`);
  - the `Crosshair`;
  - `wb_add_app ASSETS`;
  - a "Layer 3 at a glance" list linking every Layer 3 guide.
- [ ] **Step 3: Update the other guides.**
  - `mobile.md`: the `ASSETS` and Gradle `assets.srcDirs` instructions, and the `readFile` fallback.
  - `hud.md`: the crosshair, and a link to the game example.
- [ ] **Step 4: Add a notes section, "From Layer 3g":**
  - the Done list;
  - the rulings in force;
  - the follow-ups: Vulkan on iOS (MoltenVK) still manual; compass label font inheritance; `Signal::emit` with throwing slots; an `App` render-to-texture hook (still open from 3f);
  - the spec §7 asset follow-up marked closed.
- [ ] **Step 5: Run** the default job (the doc-link checks, if any) and commit `docs: game UI guide, Layer 3g README and notes`.
