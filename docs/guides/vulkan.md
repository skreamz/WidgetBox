# The Vulkan renderer (`wb::vulkan`)

`wb::vulkan` is a second renderer beside the SDL3 one. It draws the same draw data with the same shaders, and its output matches the SDL3 renderer's within 1 per channel. It is built for engines that already have a Vulkan device:

- **Embedded mode.** It records into the engine's command buffers and render passes. The engine keeps its swapchain, its queue and its frame structure.
- **Render to image.** It can draw any window into an image the engine owns, for an in-world screen, say.
- **External images.** Widgets can show the engine's own images.
- **Standalone mode.** A `Presenter` owns a swapchain, for apps without an engine. `wb::App` can run on it (section 9).

The working example is `examples/vulkan_embedded/main.cpp`, built as `widgetbox_vulkan_embedded`. The reference is the header, `include/widgetbox/vulkan.hpp`. Every rule below is stated there too.

## 1. What the module needs

- **CMake.** The module is the target `widgetbox::vulkan` (static, like every WidgetBox library), behind `WIDGETBOX_BACKEND_VULKAN` (default ON). With `find_package`, the component is `vulkan`: `find_package(WidgetBox CONFIG REQUIRED COMPONENTS vulkan)`.
- **The Vulkan headers only.** `widgetbox/vulkan.hpp` includes `<vulkan/vulkan_core.h>`. The headers are found in this order, and the first match wins:
  1. `WIDGETBOX_VULKAN_HEADERS_TARGET`.
  2. An existing `Vulkan::Headers` target.
  3. `find_package(VulkanHeaders CONFIG)`.
  4. `find_package(Vulkan)`'s `Vulkan::Headers`.
  5. The pinned Vulkan-Headers `vulkan-sdk-1.4.363.0` tarball, checked by SHA256. It is never fetched with `WIDGETBOX_USE_SYSTEM_DEPS`. For offline builds, `FETCHCONTENT_SOURCE_DIR_WIDGETBOX_VULKAN_HEADERS` points the fetch at a local copy.

  An installed WidgetBox does not ship the headers: the package config finds the consumer's own, and fails the `vulkan` component without them.
- **No loader link.** WidgetBox never links or loads `libvulkan`, `vulkan-1` or MoltenVK. You pass `PFN_vkGetInstanceProcAddr`, and every function is resolved through it and `vkGetDeviceProcAddr`. The loader can come from SDL (`SDL_Vulkan_LoadLibrary`, `SDL_Vulkan_GetVkGetInstanceProcAddr`, as the example does), from the engine's own loader, from the NDK's `libvulkan` or from MoltenVK. The header does not define `VK_NO_PROTOTYPES`, so that choice stays yours.
- **Vulkan 1.1 or later** on the device, with a graphics queue family.

`wb::vulkan::Device` makes an instance, a physical device, a logical device and one graphics queue. It is meant for tests, examples and standalone apps; engines pass their own device. It does the following:

- It picks the first discrete, integrated, virtual or CPU device (in that order) that presents to the surface when `createSurface` is set. `preferredDeviceName` is a preference: the device with exactly that name when one is usable, otherwise the usual pick (check `deviceName()` if you need that device).
- It enables `VK_KHR_swapchain` when the device has it and `instanceExtensions` include `VK_KHR_surface`. An offscreen host passes no surface extensions and gets no swapchain.
- It enables dynamic rendering when the device supports it (core 1.3, or `VK_KHR_dynamic_rendering`), and the portability extensions when they are present.
- With `validation`, it enables `VK_LAYER_KHRONOS_validation` and `VK_EXT_debug_utils` where they are installed. Every WARNING and ERROR goes to `onMessage` and to `messageCount`.
- `rendererInfo(framesInFlight)` returns a `RendererCreateInfo` for the device.

## 2. Declaring targets

A target is what WidgetBox draws into. It gets one pipeline, built when you declare the target and never later. Declare targets in `RendererCreateInfo::targets` (they get `TargetId{0}`, `{1}` and so on, in order) or with `addTarget`, which returns the next id.

```cpp
wb::vulkan::RendererCreateInfo info = myDeviceInfo;   // instance, physical device, device, queue family, apiVersion
info.framesInFlight = 2;                              // 1..8
info.pipelineCache = myPipelineCache;                 // optional
info.targets.push_back({.format = swapchainFormat, .renderPass = myRenderPass, .subpass = 0});  // TargetId{0}
info.targets.push_back({.format = VK_FORMAT_R8G8B8A8_UNORM});                                   // TargetId{1}: render to image
auto renderer = wb::vulkan::Renderer::create(info, &error);   // null, with the reason, on failure
```

`TargetDesc` has these fields:

- **`format`.** One of the supported formats, and it must support blending (`VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT` with optimal tiling). Otherwise `create` or `addTarget` fails with `target format <n> does not support blending`.
  - UNORM: `R8G8B8A8`, `B8G8R8A8`, `A8B8G8R8_PACK32`, `A2B10G10R10_PACK32`, `A2R10G10B10_PACK32`.
  - sRGB: `R8G8B8A8_SRGB`, `B8G8R8A8_SRGB`, `A8B8G8R8_SRGB_PACK32`.
  - Float: `R16G16B16A16_SFLOAT`, `R32G32B32A32_SFLOAT`, `B10G11R11_UFLOAT_PACK32`.

  Any other format fails with `unsupported target format <n>`.
- **`samples`.** WidgetBox draws into a multisampled target with `draw`, and you resolve it. `renderToImage` needs 1 sample.
- **`renderPass` and `subpass`.** WidgetBox draws inside your render pass, in that subpass. A null `renderPass` means dynamic rendering, when you enabled it (`RendererCreateInfo::dynamicRendering`). A null-`renderPass` target always works with `renderToImage`.
- **`colorAttachmentCount`.** WidgetBox writes colour attachment 0 of the subpass. Every other attachment gets a write mask of 0.
- **`depthFormat` and `stencilFormat`.** Under dynamic rendering, these describe what you bind. WidgetBox never reads or writes them, and there is no depth test.
- **`sdrWhiteScale`.** The brightness of SDR white on float targets (section 6).

## 3. The frame

A frame has two calls on the render thread, around your render pass:

```cpp
// UI thread
ctx.update(dt);
ctx.render();                                  // copies every window's draw list into the open frame
wb::vulkan::Frame frame = renderer->takeFrame();

// Render thread, recording your command buffer `cmd` for frame-in-flight slot `slot`
renderer->prepare(frame, cmd, slot);           // outside any render pass: texture creations, uploads, destructions
// ... your own work ...
vkCmdBeginRenderPass(cmd, ...);                // or vkCmdBeginRendering
renderer->draw(frame, mainWindow.id(), cmd, {TargetId{0}, extent, slot});
vkCmdEndRenderPass(cmd);
// you submit and present; WidgetBox never submits in embedded mode
```

- **`prepare`** runs outside any render pass. In order, it records every texture operation the frame includes that is not applied yet: image creation, uploads through the slot's staging ring, and destruction. Calling it again for a frame it already prepared records no texture work again, only the frame's effect passes (cheap when layers are cached), and returns true, but a `prepare` with a slot that has already drawn starts that slot's next use (see section 4). Do not call it again after a draw in the same command buffer, and do not mix two slots within one frame. A frame older than the last prepared one returns false.
- **`draw`** runs inside your pass. It writes the window's vertices, indices and uniforms into the slot's mapped rings, which is a CPU copy and legal inside a pass, then binds and draws. It returns false and records nothing in these cases: the renderer is lost; the frame is empty, foreign or from before a `recreate`; the window is not in the frame; the target is unknown or retired; the extent is zero; the transform is not a plain rotation; the slot is out of range; the target has a null `renderPass` and the device has no dynamic rendering (such a target is for `renderToImage`); nothing was ever prepared; the draw list's indices reach past its vertices; or buffer memory runs out. The header's comment on `draw` is the reference list.
- **Skipping `prepare` on a frame is supported.** `draw` still draws the frame's geometry, with the textures as of the last `prepare`. The texture operations wait for the next `prepare`, so a new glyph shows one prepared frame later. **Never calling `prepare` is not supported:** nothing can be uploaded inside your render pass.
- **The operation queue is bounded.** A full update of a texture supersedes the earlier pending updates of that texture, as the SDL3 renderer's upload queue does. So skipping `prepare` for many frames does not grow memory without bound. `Stats::queuedOpBytes` reports the pixel bytes waiting.
- **Redrawing the last frame is the idle path.** An engine that redraws its scene every frame but calls `ctx.render()` only when `ctx.needsRedraw()` is true keeps the last `Frame` and draws it again: `prepare` (which records no texture work again for a frame it already prepared, only its effect passes, cheap when layers are cached), then `draw`, exactly as for a new frame. Memory stays flat however often a frame is redrawn. With `framesInFlight = 1`, do not skip `prepare` on a redraw: it is what starts the slot's next use.
- **Effects.** `prepare` also records the frame's offscreen passes: layer contents, spread blurs and dilates, and backdrop captures and their blurs, into pooled `R16G16B16A16_SFLOAT` images (premultiplied, sRGB-encoded colour) sized from each window's pixel size. `draw` and `renderToImage` composite them. A layer whose content is unchanged is not rendered again (`Stats::layerCacheHits`), so a redraw's `prepare` is cheap. The [effects guide](effects.md) has the effects themselves.
- **Scene images (`PrepareInfo`).** A backdrop blur captures what lies behind it: transparent first (your clear colour is not WidgetBox content), then the window's scene image if you pass one, then what WidgetBox drew before it. Pass your 3D scene with `prepare(frame, cmd, slot, wb::vulkan::PrepareInfo{.scenes = scenes})`, where each `SceneImage {window, view, extent}` is a view of that window's pixels from its origin, in a non-sRGB format with premultiplied, sRGB-encoded contents, in `SHADER_READ_ONLY_OPTIMAL` when `prepare`'s commands run (render your scene first and transition it). A window listed twice uses the first entry. Without one, a backdrop captures only WidgetBox's content. The 3-argument `prepare` passes no scenes.
- **Skipped prepare and effects.** Effects composite only in a `draw` (or `renderToImage`) of the frame and slot of the **latest** `prepare`. A `draw` of a frame that was not prepared, or was prepared with another slot, or whose `prepare` was followed by another (frame N prepared on slot 0, N + 1 on slot 1, then N drawn on slot 0) draws every layer's content plainly, without effects, because its offscreen images may have been re-rendered or reused. So skipping `prepare` never shows stale effect pixels; it shows the plain content for that frame.
- **No `prepareFrame` is needed.** Texture work is queued in the renderer and applied by `prepare`, so `Context::prepareFrame` (which the SDL3 borrowing renderer needs) has no use here.

- **A turned swapchain (`DrawTarget::transform`).** A host whose swapchain is pre-rotated (`preTransform` is ROTATE_90, ROTATE_180 or ROTATE_270, on an Android phone in landscape) passes that `preTransform`, and `draw` records the window turned, so the display shows it upright:

  ```cpp
  renderer->draw(frame, mainWindow.id(), cmd,
                 {.target = TargetId{0}, .extent = swapchainExtent, .slot = slot, .transform = preTransform});
  ```

  `extent` stays the attachment's own size: after a quarter turn, the window's pixel size with width and height exchanged. Only the drawing turns. The window's size, input, effects, `PrepareInfo` scene images and a custom shader's `wbPos` stay in upright window pixels, and your own scene is yours to turn. The default is IDENTITY; a mirrored transform makes `draw` return false. The edges of distance-field text may differ slightly from the upright picture's. A `Presenter` does all this itself (section 9).

## 4. Slots and your promise

`framesInFlight` slots each own a staging ring, a vertex ring, an index ring, a uniform ring and a list of deferred releases. You pick the slot for each frame. In return you promise two things:

- **Before you record with slot `s` after recording with another slot, record with `s` for a newer frame number, or call `prepare` with `s`, the GPU work you recorded with `s` before has completed.** Wait on that slot's fence, as the example does.
- **You submit command buffers to one queue, in recording order.**

Each of those events begins a new use of the slot, which rewinds its rings. So a `prepare` and the `draw` and `renderToImage` calls after it with one slot belong to one frame's command buffers: do not call `prepare` again with that slot until they have completed. Drawing the same frame (or an older one) again with the slot you just used continues the same use.

Releases are deferred on the same terms. A destroyed texture, a replaced external binding and a forgotten framebuffer are freed when the slot whose `prepare` applied them is next reset. A ring that runs out is replaced at the slot's next use by one of the next power of two that fits what the slot asked of it. The call that overflowed uses a one-off buffer, released with the slot. Both count in `Stats::buffersGrown`.

## 5. Render-thread hosts

`render()` and `takeFrame()` turn each frame into an immutable snapshot: copies of the draw lists, plus the point in the texture-operation queue that the frame includes. The UI thread can then build the next frame while the render thread records this one.

- `Frame::number()` is the frame's identity. It strictly increases with every non-empty `takeFrame`.
- `Frame::opSequence()` is the last texture operation the frame includes. It repeats across frames that have no texture operations.
- A `Frame` is a handle to pooled storage. The pool keeps `framesInFlight + 2` frames; more outstanding frames allocate and count in `Stats::framesAllocated`.
- A `Frame` may outlive the renderer. It is then inert.

The queue and the pool share one mutex, held only to move or swap vectors. Pixel copies and premultiplication happen outside it, on the UI thread's storage.

| Thread | Calls |
|---|---|
| UI thread | `createTexture`, `updateTexture`, `destroyTexture`, `render`, `takeFrame`, `registerExternal`, `setExternalTexture` |
| Render thread (one at a time) | `prepare`, `draw`, `renderToImage`, `hasTexture`, `hasExternalTexture`, `forgetImageView`, `stats` |
| Either, while no `prepare` or `draw` runs | `addTarget`, `releaseDevice`, `recreate` (these two also while the Context makes no calls, as after `ctx.deviceLost()`) |
| Any thread | `setDeviceLost`, `deviceLost` |

`hasTexture` and `hasExternalTexture` see the GPU side, so a texture operation shows in them after the next `prepare`. The UI and the Context stay single-threaded: only `Context::post` may be called from other threads.

## 6. Colour encodings

WidgetBox colours are straight alpha and sRGB-encoded, as in CSS. RGBA8 textures are premultiplied on upload, and blending is `ONE, ONE_MINUS_SRC_ALPHA`. The target's format decides what the shader writes:

- **UNORM targets** get the encoded values as they are, so they match the SDL3 renderer exactly.
- **`_SRGB` targets** get linear values, and the hardware encodes them. Fixed-function blending then happens in linear light, so translucent pixels differ from the sRGB-encoded result (50 % white over black reads 188, not 128). Opaque pixels match. The SDL3 renderer documents the same for `_SRGB` targets.
- **Float targets** are scRGB-style linear light with BT.709 primaries, before tonemapping, and they also blend in linear light. SDR white is written as `sdrWhiteScale`: 1 by default, and `paperWhiteNits / 80` for an scRGB swapchain. A value that is not finite, or not above 0, means 1. The SDL3 renderer does the same with `RenderTarget::sdrWhiteScale`.
- **HDR10 (PQ)** targets are not drawn into directly. Draw into a float target, then convert it in your own tonemap or encode pass.

## 7. Render to image (in-world screens)

This section is for a host that records its own frames. A `Presenter`, and so `wb::App` on Vulkan, keeps an in-world screen's texture itself: `setWorldScreen` (section 9).

`renderToImage(frame, window, cmd, target)` draws a window into your image, outside any render pass, after `prepare` of the same frame.

- **The target.** `ImageTarget::target` must be declared with a null `renderPass` and 1 sample. The image needs `COLOR_ATTACHMENT` usage, and the view must be in the target's format. With dynamic rendering, the target also needs exactly one colour attachment and no depth or stencil format.
- **Layouts.** It transitions the image from `oldLayout` to `COLOR_ATTACHMENT_OPTIMAL`, after all earlier commands. Then it clears the image to `clearColor` (with `clear`) or loads it, draws the window, and transitions it to `newLayout`, before all later commands. The default `newLayout`, `SHADER_READ_ONLY_OPTIMAL`, is ready to sample, for example as an external image in another window (section 8).
- **Without dynamic rendering,** the renderer uses its own single-attachment render pass per such target (`Stats::renderPassesCreated`). It caches a framebuffer per (view, extent) (`Stats::framebuffersCreated`). Before you destroy a view it rendered into, call `forgetImageView(view)`: the cached framebuffer is released once the slot that last used it retires.
- **Ownership.** The image belongs to you. The renderer never creates or destroys it, and queue-family ownership is yours too.

A window that only goes to an image is an ordinary Context window with no OS window, such as `ctx.createWindow({.title = "terminal", .size = {360, 200}})`. It gets no input from the platform: forward input to it yourself if the in-world screen is interactive.

## 8. External images

`registerExternal(ctx, view, layout, width, height)` calls `ctx.createExternalTexture({width, height, RGBA8})` and binds your `VkImageView` under the new id. Widgets then draw it with `Painter::image` or `wb::Image`.

- **Format and contents.** The image is sampled like WidgetBox's own RGBA8 textures after upload. So the view must have a non-sRGB format, and the contents must be premultiplied and sRGB-encoded.
- **Layout.** The image must be in `layout` whenever a submitted frame samples it. Your barriers make sure of that; `renderToImage`'s `newLayout` can be one of them.
- **Lifetime.** The renderer never destroys an external view. Keep it alive until the frames that sampled it have completed. Before you destroy it, call `ctx.destroyTexture(id)` or `setExternalTexture(id, VK_NULL_HANDLE, ...)`.
- **Rebinding.** `setExternalTexture(id, view, layout)` binds another view under the same id. It applies from the next `prepare` whose frame includes it, and the old descriptor sets are freed when the slot whose `prepare` applied the change retires. `createTexture` and `destroyTexture` on the id unbind it. `TextureId::Invalid` and `TextureId{1}` (the built-in white) are ignored.
- **Descriptor sets.** Every texture and every external binding has two descriptor sets: one with the linear sampler and one with the nearest sampler (`image-rendering: pixelated`, `TextureFilter::Nearest`). Both are allocated together when `prepare` applies the texture's creation or the `setExternalTexture` binding, never in `draw`, which only picks one per command. Bindings take sets from pools of 256 sets each. A new pool is made when one is full (`Stats::descriptorPoolsCreated`).
- **As skins.** An external id works wherever a texture id does: in a `NineSlice` (a skin, a mark or a focus-ring skin), a `PartSkin`, or a `TextureRef` your `Context::setTextureResolver` callback returns. The resolver is how a theme file names an engine image (`skin: texture("engine/minimap")`). A rebind with `setExternalTexture` shows in the next frame, with no relayout. A layer that samples an external image is never cached ([effects guide](effects.md), section 8). The [skinning guide](skinning.md), section 10, has the whole story.
- **After device loss,** `recreate` forgets every binding, and the id is skipped until you bind it again with `setExternalTexture`. The Context keeps the id: `ctx.resume()` never re-creates external textures. It does mark every texture name pending, so a resolver that returns the externals you registered again (under the same ids or new ones) rebinds every skin that names them in the next `update()`.

## 9. Standalone presentation (`Presenter`)

For apps without an engine, `Presenter::create(device, renderer, info)` presents one window to a surface, and `addWindow` adds more. It owns the following:

- per window, the swapchain and its image views, a present semaphore per swapchain image, and an acquire semaphore per slot (the renderer's `framesInFlight`);
- per slot, a command pool, a command buffer and a fence;
- its own renderer target for each swapchain format, which windows of that format share.

`present(frame)` returns one of these statuses:

| Status | Meaning |
|---|---|
| `Presented` | Drawn and queued for presentation. |
| `Skipped` | Nothing recorded: paused, no surface or swapchain, a zero extent or an empty frame. With several windows, also a window the frame does not have. Also when no window got a swapchain image: after a quarter of a second for a window that is waited for, at once when all are only asked ("Bounded acquire" below). The frame's texture work was still submitted: present the next frame as usual. |
| `OutOfDate` | The swapchain was out of date and has been recreated (the frame's texture work was still submitted). Present the next frame. |
| `DeviceLost` | Recover as in section 10. |
| `SurfaceLost` | The surface reported `VK_ERROR_SURFACE_LOST_KHR` (acquire, present or swapchain creation, the surface-format query included). The swapchain is gone and the surface forgotten, as after `surfaceLost()`, and `present` skips until `setSurface`. Nothing else is lost. |
| `Failed` | A frame from another renderer, the only window not in the frame, or a Vulkan failure. A failed submit hands the slot's texture work back to the renderer, which records it again with a later frame: present the next frame as usual. |

- **Formats.** SDR picks `B8G8R8A8_UNORM` or `R8G8B8A8_UNORM` in `SRGB_NONLINEAR`. With `hdr`, it picks `R16G16B16A16_SFLOAT` in `VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT` when the surface offers it (`hdrActive()`), and SDR otherwise.
- **Present modes.** `vsync` uses FIFO. Without it, the Presenter takes MAILBOX, then IMMEDIATE, then FIFO, whichever the surface offers first.
- **Rotation.** On a turned display (an Android phone on its side) the swapchain is turned as the display is, and the Presenter draws into it turned, so the compositor need not turn every frame. Windows, input and `resize` stay upright; only `transform()` and `extent()` show it. `transform()` is how the picture is drawn turned, as a `DrawTarget::transform`; it is IDENTITY when it is not, also when the turn is left to the compositor and while there is no swapchain. After a quarter turn `extent()` has width and height exchanged. `SUBOPTIMAL` recreates the swapchain only when its size or rotation changed, never on every frame. `PresenterCreateInfo::preRotate = false` leaves the turn to the compositor, and so does the Presenter by itself for a mirrored display and for a surface that cannot have the turned swapchain. The compositor turns the picture only when the surface supports IDENTITY; without it, a picture that is not drawn turned shows unturned. Its pictures are tested with simulated rotations only, not yet on a phone.
- **Bounded acquire.** `present` waits at most a quarter of a second for a swapchain image. With several windows, one that got no image in that time is afterwards only asked, without a wait, until it has one, so it does not slow the others down. So when no window has an image, `present` can return `Skipped` at once: a loop that presents all the time then needs a pause of its own (`wb::App` waits up to 16 ms). Some Android drivers never return from an unbounded acquire when the surface goes at the wrong moment, which would stop the app's event pump with it. In embedded mode, don't acquire with `UINT64_MAX` either: treat `VK_TIMEOUT` and `VK_NOT_READY` as "skip this frame". Android 9 and earlier ignore a finite acquire timeout, so the bound only helps on Android 10 and later.
- **One Presenter per Renderer.** A second `Presenter::create` on the same renderer fails, because each Presenter waits only for its own fences and the slot promise would break. For several windows, give them all to the one Presenter.
- **Several windows.** `addWindow({surface, window, extent})` adds a window between frames. `removeWindow(window)` waits for its frames and lets go of the surface, which you then destroy. One `present(frame)` draws them all, with one submit and one fence. A window's trouble stays its own: one without a surface or an image is left out, the others are drawn, and `status(window)` says what happened to each. `present` returns `DeviceLost` or `Failed` if either happened, else `Presented` if any window was, else the status of the window given at `create`. `resize`, `surfaceLost`, `setSurface` and the getters take a `WindowId` first; without one they mean the window given at `create`. All windows share the options, and `setVsync` changes vsync for all of them.

### A scene under the UI

`presenter->setScene(window, scene)` draws your own picture under a window's UI, in place of its background. The Presenter owns the image (`Presenter::kSceneFormat`, sRGB-encoded, the window's size in pixels), and backdrop blurs show it.

```cpp
presenter->setScene(window, {
    .prepare = [&](VkExtent2D extent) { game.resizeDepth(extent); },
    .record = [&](const vulkan::SceneFrame& f) {
        // f.image is in COLOR_ATTACHMENT_OPTIMAL: draw with f.view as the colour attachment, clear
        // first, end every pass, and leave the layout as it was.
        const vulkan::WorldImage terminal = f.presenter.worldTexture(terminalId);
        game.draw(f.cmd, f.view, f.extent, f.slot, terminal);  // terminal.view is null until it was drawn
    },
    .deviceLost = [&] { game.destroyVulkanObjects(); },
});
presenter->setWorldScreen(terminal);  // a WorldScreen: its texture, drawn when its content changed
```

- **Order.** World screens, scene, UI: everything shows the current frame. `prepare` runs first, before the swapchain images are acquired. A window without an image in this frame gets no `record`.
- **Your objects.** `f.slot` is below `framesInFlight`, and the GPU is done with every earlier frame of that slot when `record` gets it: destroy what such a frame used then, or after `waitIdle()`.
- **Alpha does not count.** The scene lies over opaque black and is shown opaque. On an HDR swapchain its white is `sdrWhiteScale`.
- **A turned display.** The scene stays upright, and the Presenter turns the picture.
- **Device loss.** `releaseDevice()` calls `deviceLost` while the old device still exists. Scenes and world screens stay registered.
- **Threads.** The callbacks run on the thread that calls `present`. Call `setScene` and `setWorldScreen` there too, while no `present` runs. The comment of `vulkan::Scene` lists what a callback may call.

### `wb::App` on Vulkan

`widgetbox::app_vulkan` (`<widgetbox/app_vulkan.hpp>`) runs `wb::App` on this renderer. The App then makes the `Device`, the `Renderer` and one `Presenter` for all its windows, and does the presenting, the resizing and the recovery of section 10 itself.

```cpp
wb::AppOptions options{.title = "My game"};
options.renderer = wb::vulkan::appRenderer({.validation = kDebugBuild});
wb::App app(options);
wb::vulkan::presenterOf(app)->setScene(app.window().id(), {.record = drawWorld});
app.setContinuous(true);
return app.run();
```

The [game UI guide](game-ui.md), section 3, has a whole game on it.

- **CMake.** Link `widgetbox::app_vulkan`. It is built when both `WIDGETBOX_BACKEND_SDL3` and `WIDGETBOX_BACKEND_VULKAN` are on, and brings `widgetbox::sdl3` and `widgetbox::vulkan`. With `find_package` the component is `app_vulkan`. It is a library of its own, so an app that stays on SDL's renderer links nothing of Vulkan. You need no Vulkan loader at build time: SDL loads it.
- **No Vulkan here.** The App's constructor throws `wb::vulkan::Unavailable`, with the reason, when there is no loader, driver or device that can show the window. SDL is then as it was, so catch it and make the App again without `renderer`: it runs on SDL's renderer.
- **Your objects.** `deviceOf(app)`, `rendererOf(app)` and `presenterOf(app)` give the App's own, for scenes, world screens, external images and shaders. They are null for an App on another renderer. The comment in the header lists the calls that stay the App's. `App::renderer()`, SDL's, is null.
- **Options.** `AppRendererOptions` has validation, HDR with its white scale, a preferred device, the frames in flight and `preRotate`. Validation messages go to SDL's log, or to `onMessage`.
- **Windows.** A hidden, minimised or occluded window is not presented, so it never holds the loop up. When a window on the screen misses a frame (its swapchain, its surface or an image was missing), the App draws another by itself, also while the UI is still. As long as the window goes on without, the tries come further apart, down to four a second; the other windows keep their speed. SDL's log gets one warning when a window starts to fail (Vulkan refused a frame, or its swapchain or surface stayed away for three frames), and another only after 300 good frames in a row or 10 seconds of being well. A window that only lacks an image is not logged. The App waits a quarter of a second for an image once and then only asks, also for its only window (a `Presenter` of your own always waits for that one). While no window is shown at all, new texture contents wait in the renderer (an update of a whole texture replaces the one before).
- **Phones.** The App does all of section 11 itself: it waits for the GPU in the background, and on Android lets go of the swapchains and surfaces there and makes new ones on the way back, or before the first frame after the activity was made anew. A window that has no native window yet is not drawn until it has one; that is no failure. Textures, scenes and the device stay. On phones, do not run the App's loop, or pump SDL events, from a scene's callback (`prepare`, `record`, `deviceLost`): a background event that comes in there cannot wait for the GPU, as the frame around it is still open. On iOS that frame is then submitted in the background, for which the system may end the app. On Android SDL's pump stops inside the callback until the app is back, and the surfaces are not let go of. A callback must not loop until `App::suspended()` either: the event waits for the outer frame, so it never comes. See [Mobile](mobile.md).
- **What was tried.** The tests run on Linux, in offscreen windows, with a simulated rotation and simulated surface changes. The Android job runs on an emulator, which turns the surface in landscape; the app draws for it, but nobody has looked at that picture. Not tried yet: a phone, a window on Windows or macOS, a window on a real Wayland or X11 desktop, HDR on a real display, and MoltenVK.
- **Device loss.** The App makes the device again at once and sends `Lifecycle::DeviceReset`. Textures, scenes and world screens are there again. Bind external images again, and make what a scene owns anew in `prepare`, after `deviceLost`. A scene that throws in every frame does not stop this, and a device lost in the background is made again after the return.

## 10. Device loss

Vulkan reports a loss from submits, waits and presents. In embedded mode those are your calls; in standalone mode the `Presenter` makes them.

**Embedded:**

1. `renderer->setDeviceLost()`. From then on, `prepare`, `draw` and `renderToImage` return false and record nothing. Any thread may call it.
2. `ctx.deviceLost()`.
3. Optionally, `renderer->releaseDevice()`. It destroys everything the renderer made on the old device without waiting, and it is idempotent. Call it if you want to destroy the old device before you make the new one.
4. Make the new device.
5. `renderer->recreate(newInfo)`. The renderer object stays the same, so the Context keeps its pointer.
6. `ctx.resume()`, which re-creates every registry texture.
7. `setExternalTexture` again for each external image (or register new ones: the texture resolver is asked again for every name in the next `update()`).

`newInfo.targets` lists **every live target you declared**, in id order: those from `create` and those from `addTarget`, each with its render pass on the new device. Leave out the targets a Presenter declared: `Presenter::recreate` declares them again. Each target must match the one it stands for in format, sample count, subpass, attachment count, depth and stencil formats, white scale and whether the render pass is null. If one is missing or does not match, `recreate` returns false with the reason and changes nothing.

`recreate` destroys what is left on the old device (unless `releaseDevice` already did). It forgets every texture, external binding, cached framebuffer, queued operation and frame taken before it, then rebuilds every target under its id. **Keep the old `VkDevice` alive until `recreate` (or `releaseDevice`) returns.** `~Renderer` never waits for the GPU (you have waited first), and it is validation-clean on a lost device.

**Standalone,** when `present` returns `DeviceLost`, recover in this order, so that no child outlives its `VkDevice`:

```cpp
ctx.deviceLost();
presenter->releaseDevice();
renderer->releaseDevice();
device->recreateDevice();                       // false, with the reason, while a child still holds objects
renderer->recreate(device->rendererInfo(2));    // plus your own live targets, if you declared any
presenter->recreate(*device, *renderer);
ctx.resume();
// then setExternalTexture again for each external image
```

`Device::recreateDevice` keeps the instance and the surfaces. The library's own tests inject device loss, re-creation failures and out-of-date or suboptimal swapchains through internal hooks (`detail::DeviceAccess`, `RendererAccess` and `PresenterAccess` in `src/vulkan/renderer_detail.hpp`); they are not public API. The tests prove recovery with injected loss, which waits for the device to be idle first. A real loss cannot be produced on demand, so the validation layer's behaviour after one is unverified.

## 11. The Android lifecycle

`wb::App` on Vulkan (section 9) does all of this itself. This section is for a `Presenter` of your own.

Android destroys the window's surface when the app goes to the background. With a `Presenter`, follow the SDL3 rule: an event watch (`SDL_AddEventWatch`), with the lifecycle applied from your own loop. The Context calls (`suspend`, `resume`) belong to the UI thread. The Presenter calls (`surfaceLost`, `setSurface`), and `destroySurface` and `createSurface` around them, belong to the render thread, the one that calls `present`. Where those are one thread (as in the smoke app), that is simply your loop. A host with a separate render thread hands these calls to it, or stops it first: `setPaused(true)` does not wait for a `present` that has already started.

- **Entering the background** (`SDL_EVENT_DID_ENTER_BACKGROUND`):
  1. `presenter.setPaused(true)`.
  2. `ctx.suspend()`.
  3. `presenter.surfaceLost()`, which waits for its fences and destroys the swapchain.
  4. `device.destroySurface(device.surface())`.
- **Returning** (`SDL_EVENT_WILL_ENTER_FOREGROUND`):
  1. `presenter.setSurface(device.createSurface())`.
  2. `presenter.setPaused(false)`.
  3. `ctx.resume()`.

Textures, pipelines and the device survive; only the swapchain is rebuilt. Rotation is a resize: call `presenter.resize(newPixelSize)`, with the window's upright size, when it changes. The Presenter finds a turn by itself, also a half turn, which keeps the size (section 9). A watch that fires on another thread may call `setPaused(true)` there, which is safe from any thread. It must leave everything else to your loop, and the Presenter calls to the render thread.

**`SurfaceLost` is expected on Android.** Android destroys the surface in its `surfaceDestroyed` callback, and under SDL3 that callback does not wait for the app. SDL queues the pause, and your watch runs later, from your own event pump. So a present that races the callback may return `SurfaceLost`. The Presenter has then already let go of the swapchain and the surface, and it skips until `setSurface`. Keep following the steps above when the background event arrives (calling `surfaceLost()` again is harmless), and call `setSurface` when you return. Treat `SurfaceLost` in the foreground, with no pause following, as an error of your own loop.

The Android CI job (`cmake -DJOB=android -P tools/ci/run.cmake`) runs `tests/mobile/vulkan_smoke_app.cpp` on the test emulator. It checks the first frame with a pixel probe, background and resume with no texture re-created, and rotation with no recreation storm. That app is the reference implementation of this section. [WidgetBox on phones](mobile.md) covers the rest of the lifecycle.

## 12. iOS

The SDL3 renderer (Metal through SDL_GPU) stays the tested iOS path, and `wb::App` uses it by default. `widgetbox::vulkan` compiles for iOS: the `ios` CI job builds it. `Device` enables `VK_KHR_portability_enumeration` (with `VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR`) and `VK_KHR_portability_subset` when they are present, so a host that picks MoltenVK can run it. Running on MoltenVK is a manual check per release and has not been done yet.

## 13. Performance

- **Pipelines ahead of time.** Pipelines, shader modules, render passes and descriptor set layouts are created only in `create`, `addTarget`, `recreate`, Presenter swapchain (re)creation and a Presenter's first `setWorldScreen`, never inside a frame that draws with them. `Stats::pipelinesCreated` proves it in the tests. The two samplers (linear and nearest) are created with the device's objects in `create` and in each `recreate`: `Stats::samplersCreated` grows by 2 per device creation and is cumulative across `recreate`. Pass your `VkPipelineCache` in `RendererCreateInfo::pipelineCache` to reuse compiled pipelines across runs.
- **Zero allocation per steady-state frame.** `update`, `render`, `takeFrame`, `prepare`, `draw` and `present` allocate nothing once warm. The allocation tests count operator new around those calls only, on an unvalidated device ("a steady-state frame allocates nothing", "a steady-state presented frame allocates nothing").
- **What grows, and counts in `Stats`:** a bigger frame (ring replacements and one-off buffers in `buffersGrown`), a new texture (`imagesCreated`; `imagesLive` counts live texture images, not the built-in fallback white), a new external binding pool (`descriptorPoolsCreated`), a new render-to-image view (`framebuffersCreated`), and frames held past the pool (`framesAllocated`). `uploadBytes`, `framesPrepared` and `drawCalls` count work.
- **Effects.** Offscreen images come from a pool keyed by size (an entry unused for 120 frames is released). A pool miss inside a frame is growth and counts in `Stats::layerTexturesCreated` (`layerTexturesLive` counts the live ones); `layerPasses`, `blurPasses` and `backdropCaptures` count the passes. Custom shaders build their pipelines in `registerShader`, never in a frame. The budget is in the [effects guide](effects.md), section 10.
- **Staging.** Each slot's staging ring starts at `stagingBytesPerSlot` (4 MB by default). A larger upload uses a one-off buffer released with the slot.

## 14. Validation and testing

The GPU tests (`vkgpu:` in ctest, label `gpu`) run on the installed drivers with `VK_LAYER_KHRONOS_validation` when it is installed. Any WARNING or ERROR fails the case, and destroying the test device must log nothing. With `WB_REQUIRE_VALIDATION=1` (the `lavapipe` CI job), a missing layer fails the run. The cases that need a surface use `VK_EXT_headless_surface`, which the NVIDIA proprietary driver lacks, so they skip there. Run them with RADV or lavapipe forced, for example `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/radeon_icd.json WB_REQUIRE_VALIDATION=1 ctest --test-dir build-clang -R "vkgpu:" --output-on-failure`.

`wb::App` on Vulkan has cases of its own (`appvk:`, label `gpu`), and runs the App's own tests a second time. They need windows, so they skip on that driver too.

The harness keeps **one wb::vulkan `Device` alive at a time**. The NVIDIA proprietary driver 615.78.08 corrupts rendered images when two `VkDevice`s are alive in one process, and the same row-block corruption has been seen with one device in the process. The parity cases, which need SDL's device beside WidgetBox's, prefer a device that is not on the NVIDIA proprietary driver, and skip with a message where only that driver exists. Your own tests on that driver should expect it too.

`widgetbox_skin_gallery --vulkan` (`example_skin_gallery_vulkan_smoke`, label `gpu`) runs the skin gallery through `wb::App` for 120 frames with validation, and fails on a validation message, or unless the renderer made exactly its two samplers and no pipeline once the App ran. `widgetbox_effects_gallery --vulkan` (`example_effects_gallery_vulkan_smoke`, label `gpu`) does the same with every effect, and fails on a validation message or a pipeline created once the App ran. Both run under the offscreen video driver and are skipped without a device that presents to a headless surface. `widgetbox_vulkan_embedded` has a smoke test (`example_vulkan_embedded_smoke`, label `gpu`). It runs 60 frames into offscreen images, with validation where the layer is installed, presses a button, and fails on any validation message, on a refused call, or on a pipeline created inside a frame. It exits with 77 (skipped) without a Vulkan loader or device.
