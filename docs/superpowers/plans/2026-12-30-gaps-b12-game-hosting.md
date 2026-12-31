# Gap batch 12: game hosting — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** close gaps 32, 42, 45 and 52: a game uses `wb::App`, on SDL's renderer or on Vulkan, with its own 3D scene under the UI, and Android gets a pre-rotated Vulkan swapchain.

**Architecture:** the scene and world-screen hooks live in the two presenting renderers (`sdl3::Renderer` in owning mode, `vulkan::Presenter`); each frame records world screens, then the scene, then the UI. The App talks to a renderer through one internal interface, `detail::AppRenderer`; SDL's implementation stays in `widgetbox::sdl3`, Vulkan's lives in a new library, `widgetbox::app_vulkan`. Rotation is one 2x2 matrix in the shared vertex uniform plus turned scissors.

**Tech Stack:** C++26, SDL 3.4.18, Vulkan 1.1+, GLSL (committed SPIR-V, DXIL, MSL), doctest, CMake/Ninja. No new dependency.

**Spec:** `docs/superpowers/specs/2026-12-30-gaps-b12-game-hosting-design.md`

## Global Constraints

- **Existing API and tests hold.** Everything is added. Existing tests pass unchanged; a task names any test it must edit and why.
- **Same pixels:** with no scene, no world screen and no rotation, both renderers draw what they draw today, bit for bit.
- **Frame order:** world screens, then the scene, then the UI. The scene and every backdrop blur show this frame.
- **Exact public names:** `Scene` and `SceneFrame` (one pair in `wb::sdl3`, one in `wb::vulkan`), `setScene(WindowId, Scene)`, `setWorldScreen(WorldScreen&)`, `worldTexture(WindowId)`, `App::setContinuous`, `App::setUpdateHandler`, `App::setEventFilter`, `AppOptions::renderer`, `wb::vulkan::appRenderer`, `wb::vulkan::AppRendererOptions`, `rendererOf`, `presenterOf`, `deviceOf`, `wb::vulkan::Unavailable`, `Presenter::addWindow`, `Presenter::removeWindow`, `PresenterCreateInfo::preRotate`, `DrawTarget::transform`, `Image::setTextureName`.
- **The scene image** is `R8G8B8A8_UNORM` with sRGB-encoded colour, at the window's pixel size, owned by the renderer. A window with a scene is cleared to opaque black first, so a scene that leaves alpha below 1 looks the same.
- **An app without Vulkan does not grow** beyond what the new hooks need: `widgetbox::sdl3` never links or includes `vulkan.hpp`. `widgetbox_hello_world`'s text section is 14,976,982 bytes in `build-gcc` before the batch.
- **No allocation in a steady frame**, with or without a scene. `widgetbox_hud_bench` stays within 5 % of its value before the batch.
- **`widgetbox_vulkan` never links or loads the Vulkan loader.** `app_vulkan` gets `vkGetInstanceProcAddr` from SDL.
- **New struct fields go at the end, with defaults. No new virtual overload of an existing virtual name.**
- **Validation:** no Vulkan validation message in any new test (`ValidationScope`).
- **Android and devices:** implementers never run adb, an emulator or the Android job.
- **No real system access in tests:** no session bus, real display, audio device or the machine's own fonts.
- **CI traps:**
  - no int-to-float conversion without a cast; no `std::map::at` with string_view; no range-for over a member of a temporary; `if constexpr` for constant conditions;
  - no `std::min`/`std::max` of two integer types; `x.template add<T>()` on a dependent object;
  - no parameter or local with the name of a member of its class or of an enclosing class (MSVC C4458, clang -Wshadow);
  - no ';' in a doctest test name; a test that writes files uses a folder of its own process; `WB_TEST_NOINLINE` on a test subclass's overrides when the file also creates the plain base widget.
- **Documentation.** Each public addition gets a doc comment, and a comment made untrue is corrected by the task that does it. Behaviour changes go in the release-notes list of `docs/superpowers/notes/2026-12-20-v1-gap-audit.md`.
- **Commands.**
  - Build with `cmake --build build-gcc -j10` and check its output before testing (a failed build leaves old test programs that still pass).
  - Test with `ctest --test-dir build-gcc -R '<pattern>' --output-on-failure -j10`.
  - Vulkan window tests need headless surfaces, which this machine's NVIDIA driver lacks and its AMD one has. Run `vkgpu:` and `appvk:` cases a second time with `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/radeon_icd.json SDL_VIDEODRIVER=offscreen` in front. A case that was skipped is reported as skipped, never as passed.
  - New sources go into the CMake lists in alphabetical place.
- **Examples** carry no helper for anything this batch adds.

## Review Focus

1. **The window changes size or turns while the scene is drawn**: no stretched, black or old-size frame, and no crash when the callback still holds the old view. Tests in Tasks 4, 5 and 6.
2. **A second window opened, minimised or closed while the game runs**: the main window keeps its frame rate and its scene; the closed window's images are not used again. Tests in Tasks 3 and 9.
3. **The phone goes to the background in the middle of a frame, or its activity is re-created**: no GPU work after the pause, a new surface on return, the scene still there. Tests in Task 10, smoke in Task 13.
4. **The graphics device is lost with a scene and a world screen**: the game is told, makes its objects again, and the next frame shows both. Tests in Tasks 5, 6 and 10.
5. **A game callback throws**: the exception reaches the app's `iterate()`, no command buffer is left open, and the next frame draws. Tests in Tasks 5 and 6.

---

### Task 1: An image by name

**Files:**
- Modify: `include/widgetbox/widgets.hpp`, the source that defines `Image`, `include/widgetbox/context.hpp`, `src/core/texture_names.cpp`, `examples/scene_editor/core/scene_view.cpp/.hpp`
- Test: `tests/core/test_image_name.cpp` (new)

**Interfaces (produces):**

```cpp
explicit Image::Image(std::string textureName);
Image& Image::setTextureName(std::string name);     // "" shows nothing
const std::string& Image::textureName() const;      // "" for an image set by id
```

`setTexture` ends the following of a name.

- [ ] **Step 1: Write the failing tests:**
  - `"an image shows a named texture"`: region {32, 0, 16, 16} of a 64 x 64 texture at density 2 gives uv {0.5, 0, 0.25, 0.25} and a natural size of 8 x 8.
  - `"a named image follows its name"`: resolved later, replaced, refreshed, destroyed, and after `deviceLost()` and `resume()`; a new size lays out again within that `update()`, the same size only repaints.
  - `"an unknown name takes no room"`: measures as its padding, draws nothing, and `textureNameUnresolved` fires once.
  - `"a named image outside a Context"`: resolves when added; moved to another Context it uses that one's resolver.
  - `"setTexture ends the name"`, and a hidden image that becomes visible after its texture changed has the new size.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** `Image` reads the binding in `measure` and `paintContent`; it stores no copy. In `resolveTextureEntry`, a changed binding whose displayed size (region over density) differs also invalidates the layout of the images following that name, through a private signal of the Context. Skins still never relayout.
- [ ] **Step 4: Move `scene_editor`** to `Image(kImageTexture)`; delete `afterLayout`'s picture arithmetic, `images_` and `texturePending_`. A node keeps its own size.
- [ ] **Step 5: Run** `ctest --test-dir build-gcc -R 'image|texture|skin|scene_editor|mirror' --output-on-failure -j10`. Expect PASS.
- [ ] **Step 6: Commit** `feat(widgets): an image can show a texture by name`.

### Task 2: Drawing turned (embedded Vulkan hosts)

**Files:**
- Modify: `src/shaders/ui.vert` and its compiled files (`cmake -P tools/compile_shaders.cmake`), `include/widgetbox/vulkan.hpp`, `src/vulkan/renderer.cpp`, `effects.cpp`, `renderer_detail.hpp`, `src/sdl3/gpu_core.cpp`, `src/sdl3/effects.cpp`
- Test: `tests/vulkan/test_turn.cpp` (new, no GPU), `tests/vulkan/gpu/test_vk_turn.cpp` (new), `test_spirv_layout.cpp` (the block grows to 32 bytes)

**Interfaces (produces):**

```cpp
// DrawTarget, last field. IDENTITY, ROTATE_90, ROTATE_180 or ROTATE_270; draw refuses any other.
VkSurfaceTransformFlagBitsKHR transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;

// renderer_detail.hpp, wb::vulkan::detail
struct Turn { float m[4]; };                                  // column-major, applied to clip-space xy
std::optional<Turn> turnFor(VkSurfaceTransformFlagBitsKHR t); // nullopt: refused
VkExtent2D uprightExtent(VkExtent2D attachment, VkSurfaceTransformFlagBitsKHR t);
VkRect2D turnedRect(VkRect2D upright, VkExtent2D uprightSize, VkSurfaceTransformFlagBitsKHR t);
```

`ui.vert`: `uniform VertexUniforms { vec4 viewport; vec4 turn; }`, `gl_Position.xy = mat2(turn.xy, turn.zw) * ndc`. SDL and every offscreen pass send the identity. For an upright image of W x H, the pixel (x, y) goes to:

| Transform | Attachment size | Pixel |
|---|---|---|
| ROTATE_90 | H x W | (H - 1 - y, x) |
| ROTATE_180 | W x H | (W - 1 - x, H - 1 - y) |
| ROTATE_270 | H x W | (y, W - 1 - x) |

- [ ] **Step 1: Write the failing tests:**
  - `"turnedRect"` and `"uprightExtent"`: the table, for the corners and 200 random rects; a mirrored or INHERIT transform is refused.
  - `"a turned window equals the upright one"` (GPU), for each turn, at 160 x 96 and 97 x 61: text, clips, rounded borders, shadows, gradients, nested layers, a backdrop blur over a scene image, a custom shader that colours by `wbPos`. Turned back, each pixel is within 1 of the upright one. Shapes avoid edges exactly on pixel centres, where the fill rule may pick the other neighbour.
  - `"a refused transform records nothing"`.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Effects stay planned and drawn upright; only `draw`'s final pass turns, viewport and scissors included. `renderToImage` is always upright.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R '^(vk|vkgpu|gpu):|shader' --output-on-failure -j10`, then the AMD run. Expect PASS, with the existing parity cases unchanged.
- [ ] **Step 5: Commit** `feat(vulkan): draw into a pre-rotated swapchain`.

### Task 3: A Presenter for several windows

**Files:**
- Modify: `include/widgetbox/vulkan.hpp`, `src/vulkan/presenter.cpp`, `src/vulkan/renderer_detail.hpp`
- Create: `src/vulkan/presenter_window.hpp` (one window's surface, swapchain, images, targets and requested size, moved out of `Presenter::Impl`)
- Test: `tests/vulkan/gpu/test_vk_presenter_windows.cpp` (new)

**Interfaces (produces):**

```cpp
struct PresenterWindow { VkSurfaceKHR surface = VK_NULL_HANDLE; WindowId window{}; VkExtent2D extent{}; };
bool Presenter::addWindow(const PresenterWindow& w, std::string* error = nullptr);
void Presenter::removeWindow(WindowId window);      // waits for its frames; the host then destroys the surface
std::vector<WindowId> Presenter::windows() const;
Status Presenter::status(WindowId window) const;    // what the last present did for it
void Presenter::setVsync(bool on);                  // swapchains rebuilt before the next frame
bool Presenter::vsync() const;                      // as sdl3::Renderer::vsync: true too when a surface offers only FIFO
```

`resize`, `surfaceLost`, `setSurface`, `format`, `colorSpace`, `extent`, `hdrActive` and `target` each get an overload that takes a `WindowId` first. Without one they mean the window given at `create`.

- `present(frame)` records one command buffer: one fence and one submit, an acquire semaphore per window and slot, and one `vkQueuePresentKHR` for all acquired images, with `pResults`.
- A window that is not in the frame, has no surface or gets no image is left out; the others are drawn.
- It returns `DeviceLost` or `Failed` if either happened, else `Presented` if any window was, else the `create` window's status. With one window this is today's behaviour.

- [ ] **Step 1: Write the failing tests:**
  - `"two windows, one submit"`: two headless surfaces of different sizes; one fence wait per frame; both images counted.
  - `"one window's trouble stays its own"`: out of date, timed out, zero extent and surface lost, each injected on one window: the other is presented in the same frame, and `status` tells them apart.
  - `"windows come and go"`: added and removed between frames 100 times with frames in flight; the live object count returns to its start; removing the `create` window leaves the rest working.
  - `"a submit failure with two windows"`: the texture work is recorded again and both draw in the next frame.
  - `"device loss with two windows"`: `recreate` rebuilds both.
  - `"vsync"`: switched while running; and `"two windows allocate nothing in a steady frame"`.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Move the per-window state first, with every existing case green, and commit that alone (`refactor(vulkan): the presenter's per-window state`). Then add the rest. Fault injection hooks take an optional window.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R '^(vk|vkgpu):' --output-on-failure -j10`, then the AMD run. Expect PASS.
- [ ] **Step 5: Commit** `feat(vulkan): one Presenter for several windows`.

### Task 4: The Presenter's pre-rotation

**Files:**
- Modify: `include/widgetbox/vulkan.hpp`, `src/vulkan/presenter.cpp`, `src/vulkan/formats.cpp`, `src/vulkan/renderer_detail.hpp`
- Test: `tests/vulkan/test_formats.cpp`, `tests/vulkan/gpu/test_vk_presenter_turn.cpp` (new)

**Interfaces (produces):** `bool PresenterCreateInfo::preRotate = true;` and

```cpp
struct SwapchainShape { VkExtent2D extent; VkExtent2D upright; VkSurfaceTransformFlagBitsKHR transform; VkSurfaceTransformFlagBitsKHR drawn; };
SwapchainShape swapchainShape(const VkSurfaceCapabilitiesKHR& caps, VkExtent2D requested, bool preRotate);
```

The rule, in order:
1. The transform is `currentTransform` when `preRotate` is on and it is a plain rotation in `supportedTransforms`; else IDENTITY if supported; else `currentTransform`, drawn upright.
2. The upright size is what `swapchainExtent` gives today. (Corrected during the build: no rule for a size that is reported already turned; Android's loader reports it in the window's orientation.)
3. The extent is the upright size, with its sides exchanged for a quarter turn. If that is outside the surface's minimum and maximum, the shape falls back to IDENTITY.

- [ ] **Step 1: Write the failing tests:**
  - `"swapchainShape"`: a portrait phone; the same phone in landscape, also with a requested size from before the turn (the surface's size wins); a half turn; no requested size; a turned size out of range; mirrored and INHERIT; `preRotate` off equals today.
  - `"a turned swapchain"`, with injected capabilities: the drawn image turned back equals the upright one; `extent()` is the attachment's.
  - `"rebuilt only when it must be"`: SUBOPTIMAL for 60 frames at the same shape creates no swapchain; a half turn, which keeps the size, creates one; a quarter turn one.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** The injection hook replaces the capabilities that `refresh` reads. It creates the real swapchain with IDENTITY, since a headless surface supports no other, and can read the drawn image back.
- [ ] **Step 4: Run** the commands of Task 3. Expect PASS.
- [ ] **Step 5: Commit** `feat(vulkan): the Presenter pre-rotates`, with the release note about `extent()`.

### Task 5: World screens and the scene on SDL's renderer

**Files:**
- Modify: `include/widgetbox/backend.hpp`, `include/widgetbox/sdl3.hpp`, `src/core/render.cpp`, `src/core/context.cpp`, `src/core/world_screen.cpp`, `src/sdl3/renderer.cpp`, `src/sdl3/gpu_core.cpp/.hpp`
- Create: `src/sdl3/scene.cpp`
- Test: `tests/core/test_scene_background.cpp` (new), `tests/sdl3/gpu/test_gpu_scene.cpp` (new)

**Interfaces (produces), core:**

```cpp
virtual bool RendererBackend::hasScene(WindowId) const { return false; }  // the Context then paints no window background
std::uint64_t FrameOutput::contentHash = 0;  // last field; world screens only: changes when the screen must be drawn again
```

`contentHash` mixes `Window::contentHash()` with a count that `WorldScreen::invalidateRender()` raises, so a renderer decides by itself and never keeps a pointer to the screen.

**Interfaces (produces), `wb::sdl3`:**

```cpp
struct SceneFrame {
    SDL_GPUCommandBuffer* cmd; SDL_GPUTexture* color; std::uint32_t width, height; WindowId window; Renderer& renderer;
};
struct Scene {
    std::function<void(std::uint32_t width, std::uint32_t height)> prepare;  // no command buffer yet: create, resize
    std::function<void(const SceneFrame&)> record;                           // required
    std::function<void()> deviceLost;  // everything made on the old device is gone
};
static constexpr SDL_GPUTextureFormat Renderer::kSceneFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
void Renderer::setScene(WindowId window, Scene scene);   // an empty record removes it
bool Renderer::hasScene(WindowId window) const override;
void Renderer::setWorldScreen(WorldScreen& screen);      // until its window is gone, or removeWorldScreen
void Renderer::removeWorldScreen(WindowId window);
SDL_GPUTexture* Renderer::worldTexture(WindowId window) const;  // null until drawn once
```

Owning mode only: in borrowing mode the calls fail with `SDL_SetError`. `prepare` runs every frame before the command buffer is acquired. `record` runs only when the window got a swapchain image.

- [ ] **Step 1: Write the failing tests:**
  - `"a window with a scene paints no background"` (core, fake backend), and paints it again once the scene is removed.
  - `"contentHash of a world screen"`: unchanged in a still frame, changed by a widget and by `invalidateRender()`; 0 for an OS window.
  - `"world, scene, UI"` (GPU): the scene samples the terminal's texture, and a backdrop over the scene shows this frame's scene and terminal, with a colour that changes every frame.
  - `"the scene is shown exactly"`: a scene of random 8-bit colours reads back bit for bit under an empty UI, also with alpha 0.
  - `"a still world screen is drawn once"`; resized, its texture follows; its window destroyed, the texture is released and `worldTexture` is null.
  - `"a resize"`: `prepare` gets the new size before `record` does; with a swapchain still at another size, scene and UI are both drawn 1:1 from the top left.
  - `"a throw from prepare or record"`: reaches the caller of `render`, the command buffer is submitted or cancelled, the next frame draws.
  - `"device loss"`: `deviceLost` once per scene, before the new device exists; then `prepare` and `record`; the world screen is drawn again.
  - `"a steady scene frame allocates nothing"`.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** `GpuCore::record` gets the passes in order: one copy pass, the world screens with their effects, the scene callback, the rest. The scene goes into the window's pass as the first quad, over opaque black, and is what `sceneTexture` is to a backdrop; that capture also starts from opaque black. Windows under the offscreen driver, which cannot be claimed, are drawn into a texture through the test access, as the gpu tests do today.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R '^gpu:|world|render|context' --output-on-failure -j10`. Expect PASS.
- [ ] **Step 5: Commit** `feat(sdl3): a scene under the UI, and world screens drawn by the renderer`.

### Task 6: World screens and the scene on Vulkan

**Files:**
- Modify: `include/widgetbox/vulkan.hpp`, `src/vulkan/presenter.cpp`, `presenter_window.hpp`, `renderer.cpp`, `effects.cpp`, `renderer_detail.hpp`
- Create: `src/vulkan/scene.cpp`
- Test: `tests/vulkan/gpu/test_vk_scene.cpp` (new)

**Interfaces (consumes):** `hasScene` and `FrameOutput::contentHash` (Task 5), Tasks 2 to 4.

**Interfaces (produces), `wb::vulkan`:**

```cpp
struct SceneFrame {
    VkCommandBuffer cmd; VkImage image; VkImageView view; VkExtent2D extent;  // upright
    std::uint32_t slot; WindowId window; Presenter& presenter;
};
struct Scene {
    std::function<void(VkExtent2D extent)> prepare;
    std::function<void(const SceneFrame&)> record;   // required
    std::function<void()> deviceLost;                // while the old VkDevice still exists: destroy what you made on it
};
struct WorldImage { VkImageView view = VK_NULL_HANDLE; VkImageLayout layout{}; VkExtent2D extent{}; };
static constexpr VkFormat Presenter::kSceneFormat = VK_FORMAT_R8G8B8A8_UNORM;
void Presenter::setScene(WindowId window, Scene scene);
void Presenter::setWorldScreen(WorldScreen& screen);
void Presenter::removeWorldScreen(WindowId window);
WorldImage Presenter::worldTexture(WindowId window) const;   // SHADER_READ_ONLY_OPTIMAL while the scene records
```

- The scene image is in `COLOR_ATTACHMENT_OPTIMAL` when `record` starts, with undefined contents, and `record` leaves it there. Usage: colour attachment, sampled, transfer source and destination.
- `setScene`, `setWorldScreen` and their removal are called while no `render` or `present` runs, as `setSurface` is.
- An old scene or world image is destroyed when the slot that last used it retires.

- [ ] **Step 1: Write the failing tests:** those of Task 5 on this renderer, with their twins compared pixel by pixel to SDL's (within 1), and:
  - `"the scene under a turned window"`: for each turn, `extent` is upright and the result turned back equals the upright one, a backdrop blur included.
  - `"a scene and a second window"`: only the window with a scene calls it.
  - `"no image, no record"`: acquire timed out or out of date: `record` is not called, the frame's texture work is kept, and the next frame shows the world screen's latest content.
  - `"HDR"`: on a float swapchain the scene's white is `sdrWhiteScale`.
  - Every case without dynamic rendering too, and with 1, 2 and 3 frames in flight.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** `prepareEffects` becomes begin, one call per window, and end, so the Presenter can put the world screens and the scene between the textures and the OS windows' effects. `Renderer::prepare` calls the three in a row, so embedded hosts see no change. Images are acquired before anything that depends on them is recorded.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R '^(vk|vkgpu|gpu):' --output-on-failure -j10`, then the AMD run. Expect PASS.
- [ ] **Step 5: Commit** `feat(vulkan): a scene under the UI, and world screens drawn by the Presenter`.

### Task 7: The App's loop for games

**Files:**
- Modify: `include/widgetbox/app.hpp`, `src/sdl3/app.cpp`, `src/sdl3/app_detail.hpp`
- Test: `tests/sdl3/test_app_loop.cpp` (new)

**Interfaces (produces):**

```cpp
App& App::setContinuous(bool on);   bool App::continuous() const;
App& App::setUpdateHandler(std::function<void(double dt)> handler);
App& App::setEventFilter(std::function<bool(const SDL_Event&)> filter);   // true: kept, the UI does not see it
bool App::suspended() const;        // between DidEnterBackground and WillEnterForeground
```

- **Continuous:** a frame per iterate, held by vsync and `setFrameLimit`. While no window is visible the loop waits as it does today. When a frame reached no window (no swapchain image), the next iterate waits up to 16 ms.
- **Update handler:** before `Context::update`, also in a live-resize frame; never while suspended. `dt` is real seconds, 0 at the first call and without the time spent suspended.
- **Event filter:** sees every event of the drain except the lifecycle events, `SDL_EVENT_QUIT` and the platform's wake event. Only keyboard, text, mouse, touch, pen and gamepad events can be kept; `true` for another (a resize, a close) is ignored.

- [ ] **Step 1: Write the failing tests**, headless as `test_app.cpp`'s:
  - `"continuous"`: 50 iterates, 50 frames; off again, a still App draws none; a minimised window does not spin; the frame limit holds.
  - `"the update handler"`: order against `Context::update`, dt after a background of 200 ms, a live-resize frame, a handler that replaces itself, one that throws, one that quits.
  - `"the event filter"`: keeps a press and lets others through; a kept press whose release passes leaves nothing pressed; a kept resize is processed all the same; it never sees lifecycle, quit or wake events.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** Handlers are called on a copy, as `backHandler` is.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'App|app|loop|pacing' --output-on-failure -j10`. Expect PASS.
- [ ] **Step 5: Commit** `feat(app): continuous frames, an update handler and an event filter`.

### Task 8: The App behind one renderer interface

No behaviour changes in this task.

**Files:**
- Create: `src/sdl3/app_renderer.hpp`, `src/sdl3/app_renderer_sdl3.cpp`, `tests/sdl3/fake_app_renderer.hpp`
- Modify: `include/widgetbox/app.hpp`, `src/sdl3/app.cpp`, `app_detail.hpp`, `src/sdl3/platform.cpp`, `platform_access.hpp`
- Test: `tests/sdl3/test_app_renderer.cpp` (new), `test_device_loss.cpp` (only where it builds `AppDeviceLossHost`)

**Interfaces (produces):**

```cpp
// app.hpp: AppOptions, last field. Empty: SDL's renderer. Ignored when headless.
std::function<std::unique_ptr<detail::AppRenderer>()> renderer{};

// app_renderer.hpp, wb::detail
class AppRenderer {
public:
    virtual ~AppRenderer() = default;
    virtual const void* kind() const = 0;               // the address of a tag, for rendererOf (no RTTI)
    virtual SDL_WindowFlags windowFlags() const = 0;    // added to every window the Platform creates
    virtual void open(WindowId main, SDL_Window* window, bool vsync) = 0;   // creates the device; throws
    virtual RendererBackend& backend() = 0;
    virtual void claimWindow(WindowId id, SDL_Window* window) = 0;          // throws
    virtual void releaseWindow(WindowId id) = 0;
    virtual bool present() = 0;            // right after Context::render(): whether any window got the frame
    virtual void setVsync(bool on) = 0;
    virtual bool vsync() const = 0;
    virtual void setPaused(bool on) = 0;   // any thread
    virtual bool paused() const = 0;
    virtual void enterBackground() = 0;    // after suspend and setPaused: no GPU work left on return
    virtual void enterForeground() = 0;    // before setPaused(false) and resume
    virtual std::uint32_t failures() = 0;
    virtual bool frameSubmitted() = 0;
    virtual bool recreate() = 0;
    virtual std::string error() = 0;
};
```

- [ ] **Step 1: Write the failing tests** with `FakeAppRenderer`, which records its calls: `"start and end"` (flags before the window, open before the first claim, released before the SDL window goes), `"background and foreground"`, `"device loss steps"`, `"an off-thread pause"`, `"a claim that throws rolls the window back"`, `"an open that throws leaves SDL as it was"`.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** `App::Impl` holds an `AppRenderer`. `App::renderer()` returns SDL's, else null. The Platform takes extra window flags through its access struct.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'App|app|device|platform|^gpu:' --output-on-failure -j10`. Expect PASS with `test_app.cpp` untouched.
- [ ] **Step 5: Commit** `refactor(app): the App talks to its renderer through one interface`.

### Task 9: `widgetbox::app_vulkan`

**Files:**
- Create: `include/widgetbox/app_vulkan.hpp`, `src/app_vulkan/CMakeLists.txt`, `src/app_vulkan/app_vulkan.cpp`, `src/app_vulkan/app_renderer_vulkan.hpp`, `tests/app_vulkan/test_app_vulkan.cpp`, `tests/app_vulkan/main.cpp`
- Modify: `CMakeLists.txt`, `tests/CMakeLists.txt`, `cmake/WidgetBoxInstall.cmake`, `cmake/WidgetBoxConfig.cmake.in`, `tests/consumer_install/*`, the header lists that the docs and consumer checks read

**Interfaces (produces):**

```cpp
namespace wb::vulkan {
struct AppRendererOptions {
    bool validation = false;
    bool hdr = false;
    float sdrWhiteScale = 1.0f;
    std::string preferredDeviceName{};
    std::uint32_t framesInFlight = 2;
    bool preRotate = true;
    std::function<void(MessageSeverity, std::string_view)> onMessage{};   // empty: SDL's log
};
struct Unavailable : std::runtime_error { using std::runtime_error::runtime_error; };
std::function<std::unique_ptr<wb::detail::AppRenderer>()> appRenderer(AppRendererOptions options = {});
Renderer* rendererOf(App& app);      // these three: null unless the App runs on Vulkan
Presenter* presenterOf(App& app);
Device* deviceOf(App& app);
}
```

The library is built when both the SDL3 and the Vulkan modules are, and installs as component `app_vulkan`, which needs `sdl3` and `vulkan`.

- [ ] **Step 1: Write the failing tests**, ctest prefix `appvk: `, label `gpu`, `SDL_VIDEODRIVER=offscreen`, exit code 77 when there is no usable Vulkan:
  - `"an App on Vulkan draws"`: frames presented, no validation message, `App::renderer()` null, the three accessors set; each null for a headless App and for one on SDL's renderer.
  - `"no usable Vulkan"`: with a loader path that does not exist, `Unavailable` with a reason; then an App without the option starts in the same process.
  - `"several windows"`: opened, torn off a dock, resized, closed in any order, closed from a handler during a frame; surfaces destroyed before their SDL window.
  - `"hidden and minimised windows"`: the App never waits a quarter of a second for one of them.
  - `"vsync, HDR where offered, a preferred device, 1 and 3 frames in flight"`.
  - `"a scene through the App"`: continuous, with a world screen, through `presenterOf`.
  - The cases of `test_app.cpp` that do not need the SDL renderer, built a second time with this renderer (a macro chooses the options; no copied cases).
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.** `open` creates the Device on the main window's surface, then the Renderer and the Presenter. Later windows get a surface from `SDL_Vulkan_CreateSurface` and `addWindow`. A window that is hidden or minimised is not presented. `present()` takes the frame and maps the status; `Failed` counts as a failed frame, `DeviceLost` starts the App's device-loss step at once.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R '^appvk:|App|consumer' --output-on-failure -j10`, then the AMD run. Expect PASS. Check that `nm -C build-gcc/examples/widgetbox_hello_world | grep -c wb::vulkan` prints 0, and report the text section's size.
- [ ] **Step 5: Commit** `feat(app): wb::App on Vulkan, as its own library`.

### Task 10: Lifecycle and device loss on Vulkan

**Files:**
- Modify: `src/app_vulkan/app_vulkan.cpp`, `app_renderer_vulkan.hpp`, `src/sdl3/app.cpp`
- Test: `tests/app_vulkan/test_app_vulkan_lifecycle.cpp` (new)

- **Background:** after `suspend` and `setPaused`, wait for the GPU. On Android, also let go of every swapchain and surface.
- **Foreground:** on Android a new surface per window, then unpause and resume. If there is no native window yet, the surface is made at the first frame that finds one.
- **A moved surface:** on Android, a window whose native window pointer changed gets a new surface before the frame, as `reclaimMovedSurfaces` does for SDL's renderer.
- **Device loss:** `ctx.deviceLost()`, each scene's `deviceLost`, `presenter.releaseDevice()`, `renderer.releaseDevice()`, `device.recreateDevice()`, `renderer.recreate`, `presenter.recreate`, `ctx.resume()`, then `Lifecycle::DeviceReset`.

- [ ] **Step 1: Write the failing tests** (a test access turns the Android steps on elsewhere and changes the native window pointer):
  - `"background and return"`: 20 times, with frames in flight, two windows and a scene; one new swapchain per return, textures kept.
  - `"a surface lost during a frame"` before the background event arrives: no failure counted, no device-loss step, drawn after the return.
  - `"a re-created activity"`: the pointer changes with and without lifecycle events.
  - `"the foreground comes before the window"`: no surface yet: nothing drawn, no error, drawn once it exists.
  - `"device loss"`: with two windows, a scene and a world screen; one that fails twice, then succeeds; one that gives up as SDL's does, with the same message; a loss while in the background is handled on return.
  - `"low memory"`: `trimMemory` between frames; the next frame is right.
- [ ] **Step 2: Run to see them fail.**
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the commands of Task 9. Expect PASS.
- [ ] **Step 5: Commit** `feat(app): the phone lifecycle and device loss on Vulkan`.

### Task 11: The three galleries

**Files:**
- Modify: `examples/game_menu/main.cpp`, `examples/effects_gallery/main.cpp`, `examples/skin_gallery/main.cpp`, `examples/CMakeLists.txt`

- [ ] **Step 1:** Record each program's smoke output on both renderers.
- [ ] **Step 2:** Delete the `VulkanMenu` and `VulkanGallery` classes, their SDL sessions and their `Unavailable`. `--vulkan` sets `AppOptions::renderer = wb::vulkan::appRenderer({.validation = true})`. The checks after the run stay, read through `rendererOf` and `deviceOf`. `wb::vulkan::Unavailable` still prints why and exits with 77 (1 with `WB_REQUIRE_GPU`).
- [ ] **Step 3: Run** `ctest --test-dir build-gcc -R 'example_(game_menu|effects|skin)' --output-on-failure`, then the AMD run; the ready lines' counts equal Step 1's. Take a picture of each program on both renderers under the offscreen driver and compare them by eye.
- [ ] **Step 4: Commit** `examples: the galleries run on Vulkan through wb::App`, with the lines removed in the message.

### Task 12: The game example

**Files:**
- Delete: `examples/game_ui/host/host_sdl3.cpp`, `host_vulkan.cpp`, `host_headless.cpp`
- Create: `examples/game_ui/host/run.cpp` (one `run(const Options&)` for every renderer)
- Modify: `examples/game_ui/host/scene_sdl3.*`, `scene_vulkan.*` (their colour image, terminal image and blit code goes; pipelines, mesh, depth buffer and uniforms stay), `main.cpp`, `options.hpp`, `tour.*`, `examples/CMakeLists.txt`

- The scene drawing becomes a `Scene`; the terminal a `setWorldScreen`; the terminal's rays an event filter; `GameUi::update` the update handler; the loop `setContinuous(true)`.
- No SDL or Vulkan window, device, swapchain, lifecycle or native-module code is left in the example. If something is missing from the library for that, stop and report it as a gap; do not write a helper.
- Every log line that `tools/mobile/android_smoke.sh` and `examples/CMakeLists.txt` wait for keeps its exact text. A line that no longer has a source is reported, with a proposal for the script.
- Without a usable GPU, `--exit` still ends with 77, and a normal start falls back to the headless App as today.

- [ ] **Step 1:** Record the tour's output for `--headless`, SDL and `--vulkan`, and a picture of the arena, the pause menu and the terminal on each.
- [ ] **Step 2: Write the failing check:** the tour's terminal step also checks that the texture the scene sampled is from the same frame (no one-frame lag).
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'game_ui' --output-on-failure -j10`, then the AMD run; the pictures match Step 1's but for animation. Build the example for Android with the existing `build-ndk` folder (no device).
- [ ] **Step 5: Commit** `examples: game_ui on wb::App`, with the lines removed in the message.

### Task 13: Guides, notes and the phone checks

**Files:**
- Modify: `docs/guides/game-ui.md` (sections 3, 5 and 8), `docs/guides/vulkan.md` (7, 9 to 11, and a new section on `app_vulkan`), `docs/guides/mobile.md` (3, 4, 10 and 13), `docs/guides/embedding-sdl3.md` (9), `docs/guides/windows.md`, `docs/guides/skinning.md` (images by name), `docs/guides/packaging.md` (the new component), `README.md`, the gap audit (gaps 32, 42, 45 and 52 closed, release notes), `tools/mobile/android_smoke.sh`

- [ ] **Step 1: The guides.** Game-ui section 3 starts from `wb::App` with a scene, one listing per renderer, compiled by the docs test as the other listings are. It keeps a short part on embedding without the App. The mobile guide says that only Vulkan avoids the rotation cost on Android, why, and how a host with its own swapchain passes `DrawTarget::transform`.
- [ ] **Step 2: The smoke script.** Game mode keeps its steps for both renderers. On Vulkan it also logs the surface's `currentTransform` in landscape and says plainly whether the emulator ever reported a turn.
- [ ] **Step 3: The hardware checklist** (`mobile.md` section 10): on a real phone in landscape, both ways up, `game_ui --vulkan`: upright picture, clicks land, the log shows ROTATE_90 or ROTATE_270 and no SUBOPTIMAL stream, and the frame time against `preRotate = false`.
- [ ] **Step 4: Run** `ctest --test-dir build-gcc -R 'docs|guide' --output-on-failure -j10` and the docs job. Expect PASS.
- [ ] **Step 5: Commit** `docs: hosting a game on wb::App`.

## After the tasks (done by the controller)

1. The whole-branch review, on the most capable model, with the Review Focus list.
2. Full checks, in parallel where they do not share a GPU or overload the machine:
   - gcc (all suites, both GPUs), clang, clang with libc++, gcc 15 and gcc 16 Release jobs, ASan, TSan, nocode, docs, shaders, old HarfBuzz, Wine;
   - the Android job on its own emulator, for `game_ui` on both renderers, in landscape;
   - `hud_bench` and the size of `widgetbox_hello_world` against the numbers before the batch.
3. The finish report with every ruling, then the question whether to merge and push.
