# Embedding WidgetBox in an SDL3 host

This guide is for a host that already owns its SDL window, its `SDL_GPUDevice` and its main loop (a game, an editor, a tool) and wants WidgetBox to draw its UI into the host's frames. The working example is `examples/embedded/main.cpp`, built as `widgetbox_embedded`. The headers are the reference: `widgetbox/sdl3.hpp` (Renderer, Platform) and `widgetbox/context.hpp` (Context).

If you do not need to own the loop, use `wb::App` instead (see the last section). If your engine renders with Vulkan itself, with its own `VkDevice`, render passes and command buffers, embed `wb::vulkan` instead: see [The Vulkan renderer](vulkan.md) and the `widgetbox_vulkan_embedded` example. The `wb::sdl3::Platform` parts of this guide apply there too: sections 4, 6 and 8, and section 5's window handlers, with your own swapchain in place of the window claim.

## 1. Objects and ownership

| Object | Owner | Notes |
|---|---|---|
| `SDL_Window` (main) | host | Mapped to a WidgetBox window with `Platform::attachWindow`. WidgetBox never destroys it. |
| `SDL_GPUDevice` | host | Shared with `sdl3::Renderer::createBorrowing(device)`. |
| Swapchain claims | host | The host calls `SDL_ClaimWindowForGPUDevice` and `SDL_ReleaseWindowFromGPUDevice`. A borrowing renderer never claims. |
| Command buffer | host | Acquired and submitted by the host each frame. WidgetBox records into it. |
| `wb::Context` | host | The widget trees, layout, input, textures. No SDL, no GPU. |
| `wb::sdl3::Platform` | host | Events, windows created by WidgetBox (detached windows), clipboard, cursors, the wake event. |
| `wb::sdl3::Renderer` (borrowing) | host | Pipelines, buffers and the textures WidgetBox creates (glyph atlas pages, images). Never the device, the targets or external textures. |
| External textures | host | Host `SDL_GPUTexture`s that widgets draw with `Painter::image` (section 7). |

Setup, as in the example:

```cpp
wb::sdl3::Platform platform;
auto renderer = wb::sdl3::Renderer::createBorrowing(device);  // null + SDL_GetError() on failure
wb::Context ctx;
wb::Window& main = ctx.createWindow({.title = "My tool", .size = {960, 640}});
platform.attachWindow(main, hostWindow);
ctx.setPlatform(&platform);
ctx.setRenderer(renderer.get());
ctx.setWakeHook(platform.wakeHook());
#if WB_SDL3_HAS_TEXT
wb::text::install(ctx);  // real text, when widgetbox::text is built
#endif
```

Replacing a platform later with `ctx.setPlatform(&other)` calls the old one (`destroyWindow`, and `setTextInput(id, std::nullopt)` for a window with active text input), so the old platform must still be alive at that call. Destroy it only afterwards.

A window attached with `attachWindow` gets no theme background by default (`WindowDesc::clearBackground` resolves to false for a window not created through the platform), so the UI draws over whatever the host put in the target.

**Window calls on an attached window.** `Window::setFullscreen`, `maximize`, `minimize`, `restore`, `setMinSize`, `setMaxSize`, `setResizable` and `setWindowSize` work on the host's window as on one WidgetBox created ([windows guide](windows.md)). `attachWindow` reports the host window's state at once, and `Platform::processEvent` reports every later change from SDL's window events through `Window::applyState`, so `state()` and `stateChanged` follow the window whoever changed it. A host that does not pass its window events to `processEvent` calls `main.applyState(...)` itself with the real state. Limits the host set on its own window stay until the same kind of limit is set through the `Window`, and are converted with the window's own scale, now and after it moves to another display. Native file dialogs (`sdl3::FileSystem::setNativeDialogs`) work without `wb::App`: the answer is posted to the window's own `Context`. Frame pacing, keep-awake and orientation are the host's: its loop and its own SDL calls decide them.

## 2. The per-frame call order

1. Drain SDL events: `platform.processEvent(ctx, e)` for each one. Handle `SDL_EVENT_QUIT` yourself.
2. `platform.syncWindows(ctx)` (pixel size and display scale of every mapped window).
3. `ctx.update(dtSeconds)`: input routing, posted jobs, timers, styles, layout. Pass the real time since the last call, also after your loop slept: what an event of this update starts plays from its beginning all the same. Something you start yourself between two updates gets the whole `dt` ([animation guide](animation.md), section 3).
4. `ctx.prepareFrame()`: paints every window now.
5. `cmd = SDL_AcquireGPUCommandBuffer(device)`.
6. The host's own passes (its scene, its render-to-texture work).
7. `renderer->beginFrame(cmd)`.
8. For each window to draw: acquire its target (`SDL_WaitAndAcquireGPUSwapchainTexture`, or a texture of your own), record any host pass on it (a clear to your background, say), then call `renderer->setTarget(id, {texture, format, width, height, clear = false})`. With `clear = false` WidgetBox loads the target and draws over it; `clear = true` makes WidgetBox clear it to `clearColor` instead.
9. `ctx.render()`: records one copy pass and one render pass per targeted window into `cmd`. It never acquires a swapchain and never submits. No pass may be open on `cmd` when it runs.
10. `SDL_SubmitGPUCommandBuffer(cmd)`.

Host passes may be recorded anywhere between acquiring `cmd` and `render()`, also between `beginFrame` and `render()`, as long as none is open when `render()` runs. `beginFrame` and the targets are forgotten after each `render()`, so every frame needs both again.

**Why `prepareFrame`.** Painting can create GPU textures: a new glyph atlas page, an image the first time a widget draws it. `SDL_CreateGPUTexture` is not harmless while your command buffer is open: on Vulkan it submits an internal command buffer and can defragment memory that textures referenced by `cmd` use. `prepareFrame()` runs the font provider's `beginFrame()` (atlas eviction) and paints every window before `cmd` exists, so every texture the frame needs is created at a safe moment; the next `render()` paints nothing and creates no texture.

The prepared frame is consumed by the next `render()`. `update()`, creating or destroying a window, `Window::resize`, `Window::setDpiScale`, `setUserScale` (each when the value changes), `setTheme`, `setFontProvider`, `suspend()` and `deviceLost()` discard it; `render()` then paints itself, as it does without `prepareFrame`. So keep steps 3 and 4 together and do nothing between `prepareFrame()` and `render()` that changes the UI.

**The old order** (`beginFrame(cmd)` then `render()`, no `prepareFrame`) still draws correctly, but if a texture is created while `cmd` is open the renderer logs one message per renderer in `SDL_LOG_CATEGORY_GPU`, naming `Context::prepareFrame()`. It is logged with `SDL_LogError`, so SDL shows it under its default log priorities, with no setup on your side. `Renderer::gpuTexturesCreated()` counts the textures the renderer has created, if you want to assert it in a test.

**Target formats.** `RenderTarget::format` decides what WidgetBox writes, as on the Vulkan renderer ([Vulkan guide](vulkan.md), section 6):

- **UNORM** (8 bits or 10) gets the sRGB-encoded values as they are.
- **`_SRGB`** gets linear values, which the hardware encodes. Blending is in linear light, so translucent pixels differ (50 % white over black reads 188, not 128).
- **Float** (`R16G16B16A16_FLOAT`, `R32G32B32A32_FLOAT`, `R11G11B10_UFLOAT`) gets linear light with BT.709 primaries, before tonemapping, also blended in linear light: sRGB 128 reads 0.216. White is written as `RenderTarget::sdrWhiteScale`: 1 by default, and `paperWhiteNits / 80` for an scRGB swapchain (`SDL_GPU_SWAPCHAINCOMPOSITION_HDR_EXTENDED_LINEAR`, where 1 is 80 nits). A value that is not finite, or not above 0, means 1. `clearColor` is written as you give it, so there it is linear and not scaled.
- **Float formats with fewer channels** (`R16_FLOAT`, `R16G16_FLOAT`, `R32_FLOAT`, `R32G32_FLOAT`) are not meant as targets: they get the sRGB-encoded values of the channels they have, and `sdrWhiteScale` does nothing.
- **HDR10 (PQ)** is not supported (`SDL_GPU_SWAPCHAINCOMPOSITION_HDR10_ST2084`): its 10-bit UNORM format would get sRGB-encoded values. Draw into a float target, then convert it in your own tonemap or encode pass.

A `sceneTexture` is read the same way whatever its format: its values count as premultiplied and sRGB-encoded, in a float texture too. A scene in linear light must be encoded before it is given as one.

## 3. Hosts that only call `paintWindow`

A host can skip `Context::render()` and use `ctx.paintWindow(window)` to get each window's `DrawList` (for its own renderer, say). Then:

- Call `ctx.fonts().beginFrame()` once per frame, before painting the first window. `render()` and `prepareFrame()` do this for you; without it the glyph atlas never evicts and grows until it thrashes.
- With an SDL_GPU renderer, paint before acquiring the command buffer, for the same reason as `prepareFrame`.
- `paintWindow` does not lay out: call `update()` first.

## 4. The host-side wake hook

`Context::post(job)` is the one Context call other threads may make. After queuing the job it calls the wake hook, so a loop blocked in `SDL_WaitEvent` / `SDL_WaitEventTimeout` wakes up and runs the job in its next `update()`.

`Platform::wakeHook()` returns a ready-made hook: it pushes one coalesced SDL event of type `platform.wakeEventType()` unless one is already pending. `processEvent` consumes that event and clears the pending flag. So never flush or consume the wake event yourself (for example with `SDL_FlushEvents` over all types): the flag stays set and no further wake is pushed. The hook shares state with the Platform through a shared pointer and stays safe to call after the Platform is gone.

A host with its own wake mechanism (a condition variable, an OS event) can write its own hook. It runs:

- on the posting thread, with no Context lock held;
- so it must be thread-safe and cheap;
- and it may call `post()` but no other Context method.

An exception it throws propagates to the poster, and the job stays queued. After `setWakeHook` returns, a `post()` already running on another thread may still call the previous hook: own everything the hook uses through the callable (capture a `shared_ptr`), not by reference.

A host that renders continuously (as the example does) does not need to wait, but the hook costs nothing, and it keeps a host that sleeps when idle responsive.

## 5. Detached windows on the host device

`ctx.createWindow({.detached = true, ...})` asks the platform for a new OS window, which the Platform creates and owns. In borrowing mode the host must put that window on its device, through the Platform's handlers (one of each; setting one again replaces it, `nullptr` removes it):

- `setWindowCreatedHandler`, called as `(id, sdlWindow)`: claim it (`SDL_ClaimWindowForGPUDevice(device, sdlWindow)`) and remember it. If it throws, `createWindow` destroys the new SDL window and rethrows, so Context rolls the window back.
- `setWindowDestroyingHandler`, called as `(id, sdlWindow)` before `SDL_DestroyWindow` whenever a mapped window is forgotten (`detachWindow`, `destroyWindow`, `syncWindows`, a replaced mapping, a rollback, `~Platform`). Wait for the GPU (`SDL_WaitForGPUIdle`, so no frame in flight still uses its swapchain) and release the claim.
- `setCloseRequestHandler`, called as `(id)`: the user clicked a window's close button. The example stops its loop for the main window and routes the others through `w.requestClose()`, destroying a window that has no close handler (below).

A window may have a close handler (`Window::setCloseHandler`) that decides what closing it means: it may destroy the window, hide it, move its content elsewhere or keep it open. The dock's torn-off OS windows set one. A host routes its close events through `w.requestClose()`: it runs the handler inside a dispatch scope, so removals and window destruction the handler asks for happen when it returns, and it returns true. It returns false, and does nothing, when the window has no handler; then the host applies its own default. `wb::App` does this for detached windows:

```cpp
platform.setCloseRequestHandler([&](wb::WindowId id) {
  if (id == mainId) { running = false; return; }
  for (wb::Window* w : ctx.windows())
    if (w->id() == id) {
      if (!w->requestClose()) ctx.destroyWindow(*w);  // no handler: close it
      return;
    }
});
```

Do not touch `w` after `requestClose()` returns true: the handler may have destroyed it.

Route a dock float's close through `requestClose()` so the dock's close action runs (`DockSpace::floatCloseAction()`: closing the closable panels, docking the others back). Destroying such a window yourself with `ctx.destroyWindow` skips that action: the DockSpace parks its panels as closed without asking `canClose` before the window's widgets go, so the panels and any `DockPanel&` you hold stay valid, each emits `closed` at the next update, and `showPanel` brings it back. An exception from the handler propagates out of `requestClose()` (and so out of `processEvent`) after its dispatch scope has ended.

A sticky drag (`Context::startStickyDrag`, the dock's pick mode where window positions are unknown) drops on the user's next click, which never comes when the user switches to another app. `Platform::processEvent` handles this: on `SDL_EVENT_WINDOW_FOCUS_LOST` during `ctx.dragSticky()` it posts a job that calls `ctx.cancelDrag()` when the keyboard focus is in no window of this Platform. It is posted, so a dropping click already queued is routed first, and focus moving between your own windows does not cancel. A host that does not pass its events to `processEvent` does the same itself:

```cpp
if (lostFocusToAnotherApp && ctx.dragSticky()) ctx.cancelDrag();
```

A remapping screen that takes modifiers (`InputCaptureOptions::modifierKeys`) takes Alt when it is released alone. When the user presses Alt+Tab, SDL releases Alt itself as the window loses the focus, just before `SDL_EVENT_WINDOW_FOCUS_LOST`. `Platform::processEvent` calls `ctx.keyboardFocusLost()` on that event, so that release binds nothing and the capture goes on. With `combinations` off a modifier is taken as soon as it is pressed, so there Alt+Tab binds Alt. A host that does not pass its events to `processEvent` makes the call itself, after queueing the key-ups.

The way back has the same trap. When the window gets the focus while a modifier is held (Alt+Tab, Super+2), SDL on X11 and Wayland sends a key-down for it just after `SDL_EVENT_WINDOW_FOCUS_GAINED`. `Platform::processEvent` calls `ctx.keyboardFocusGained()` on that event. The modifier then counts as held since before: it reaches the widgets and goes into `CapturedInput::mods`, but it is not taken, neither then nor when it is released. This holds for a modifier's first key-down in the same `update()`, before any other press. So a host makes the call before it queues the key-downs, and passes on all waiting events before it updates:

```cpp
if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST) ctx.keyboardFocusLost();
if (e.type == SDL_EVENT_WINDOW_FOCUS_GAINED) ctx.keyboardFocusGained();
```

Each frame, draw every window in `ctx.windows()` that you have a target for. The example keeps a per-window record (claimed, or an offscreen texture) keyed by `SDL_Window*` (`platform.sdlWindow(id)` finds it for a WidgetBox window); the window-destroying handler releases only what the record says it holds, so a window that was never claimed is never released.

The window-destroying handler is not called for a host window you destroy without `detachWindow` first: `processEvent` drops it on `SDL_EVENT_WINDOW_DESTROYED`, when the handle is already gone. So call `platform.detachWindow(id)` before `SDL_DestroyWindow` on a window you attached.

### Tear-off: what a platform adapter implements

`wb::sdl3::Platform` provides everything below, so a host that embeds it gets the dock's full tear-off (on Wayland, which reports no window positions, the degraded mode of the second item). A host that writes its own `PlatformBackend` adapter gets as much as it implements; every optional member has a default (capabilities all off; `moveWindow` and `setPointerCapture` answer `false`, `globalPointerPos` `nullopt`, `displays` empty, and `raiseWindow` does nothing), so an adapter that implements none of them compiles and behaves as before. What each piece buys:

- `supportsMultipleWindows()` true and `createWindow` honouring `WindowDesc::detached`: detachable panels (`DockPanel::setDetachable(true)`) float in their own OS windows. Without it they float in frames inside the main window, as on phones.
- `windowOrigin`, `windowScale` and `windowAt` (the desktop space; `windowAt` answers the topmost window where windows overlap and never a `WindowKind::Preview` window): a tear-off opens where the pointer was released, tabs drag back across windows, and saved layouts record desktop positions. Positions are known for a window exactly when `windowOrigin` answers for it; `capabilities().windowPositions` documents this and gates nothing. Without them the platform places a torn-off window, and a tab dragged out of an OS float continues as the pick mode (`DockSpace::beginDockTo`, "Dock To..."), as on Wayland.
- `capabilities()`, reporting what the adapter implements, plus the five optional calls it names:
  - `moveWindows`: `moveWindow(id, desktopTopLeft)` and `WindowDesc::desktopPos` at creation (where a torn-off or restored window opens; a whole float dragged over nothing moves).
  - `previewWindows` (with `moveWindows`): `createWindow` with `WindowKind::Preview` gives a borderless, always-on-top window that never takes focus, shown at once. The drag's ghost follows the pointer in it outside every window; without it the preview stays inside the windows.
  - `raiseWindows`: `raiseWindow(id)`. A torn-off or re-docked window comes to the front, and a dock drag resting over a window for `DockSpace::kDockRaiseDelay` raises it.
  - `pointerCapture`: `setPointerCapture(id, on)`, so a drag keeps the pointer outside its window where the host has no automatic capture.
  - `displays`: `displays()`, the usable desktop rects. A restored window whose top strip meets no display moves onto the nearest one; without it windows restore as saved.
  - `globalPointer`: `globalPointerPos()`, offered for hosts; the dock does not use it.
- Close events routed through `w.requestClose()` (the `requestClose` paragraph above, in this section): closing an OS float window closes its closable panels and docks the others (and any whose `canClose` refuses) back (`DockSpace::setFloatCloseAction`).
- Events routed through `Platform::processEvent`, or the host's own `cancelDrag` on focus loss (the sticky-drag paragraph above): the pick mode ends when the user switches to another app.

A throwing capability call, or a throwing `createWindow` for a torn-off or Preview window, is treated as unsupported: the dock floats a frame instead, and the drag shows no OS preview.

## 6. Teardown and handler rules

From `sdl3.hpp` and `context.hpp`:

- Destroy the Context first. It calls neither backend in its destructor.
- The Platform calls its handlers for as long as it lives. Clear the window-created and window-destroying handlers (`setWindowCreatedHandler(nullptr)`, `setWindowDestroyingHandler(nullptr)`) before destroying anything they capture.
- `~Platform` fires the window-destroying handler for each mapped window (attached ones included), destroys the windows it owns and never destroys attached host windows. It must run before `SDL_Quit`.

With a renderer wired to the handlers, the two valid orders after the Context are:

1. Clear the handlers, destroy the Renderer, then the Platform (what `wb::App` does with its owning renderer); or
2. Destroy the Platform first with the handlers still set: `~Platform` releases each window through the window-destroying handler while everything the handlers use is alive. Then destroy the Renderer.

And never:

- destroy the Renderer (or whatever else a handler captures) while a handler that captures it is still set: `~Platform` would call into it;
- destroy the Platform before the Renderer with the handlers cleared, when the Renderer claims the windows: it would still claim destroyed windows.

In borrowing mode the claims belong to the host. When no handler captures the Renderer, the order between the Renderer and the Platform does not matter; keep the handlers set while the Platform is destroyed, so that `~Platform` releases the host's claims through the window-destroying handler. The example's handlers capture only the host's device and its window records, which outlive the Platform. So it destroys the Context, then the Renderer, then the Platform with the handlers still set (`~Platform` releases every claim), then releases its own textures, destroys the device, destroys its main window and calls `SDL_Quit`. Its close-request handler captures the Context, which goes first; that is safe because only `processEvent` calls it, never `~Platform`. The example keeps everything it owns in one `Host` object, declared before the WidgetBox objects, whose destructor does this host teardown on the normal path and when something throws; a command buffer that a throwing frame never submitted is cancelled (or submitted, once a swapchain texture was acquired on it, because SDL cannot cancel those).

## 7. External textures

A host can render into its own `SDL_GPUTexture` (a 3D viewport, a video frame) and have widgets draw it:

```cpp
TextureId id = renderer->registerExternal(ctx, hostTexture, width, height);
// in a widget: p.image(id, rect, {0, 0, 1, 1});
```

`registerExternal` calls `ctx.createExternalTexture({width, height, RGBA8})` and binds the texture under the new id. `setExternalTexture(id, tex)` re-binds (null unbinds), and `hasExternalTexture(id)` tells whether one is bound.

**Requirements.**

- Create the texture on `renderer->device()`, as a 2D texture with `SDL_GPU_TEXTUREUSAGE_SAMPLER` (plus `COLOR_TARGET` if you render into it).
- It is sampled like WidgetBox's own RGBA8 textures after upload, so its contents must be **premultiplied alpha**, sRGB-encoded, in a non-sRGB format such as `R8G8B8A8_UNORM`. A colour with alpha `a` is stored as `{r*a, g*a, b*a, a}`.
- If you render into it in the same command buffer, do it before `ctx.render()` (step 6 above). SDL_GPU orders the passes within one command buffer.

**Destruction rule** (except after a device re-creation: see "Suspend and device loss" below). Before `SDL_ReleaseGPUTexture`, call `ctx.destroyTexture(id)` (or `renderer->setExternalTexture(id, nullptr)` to keep the id). Frames already submitted are safe, because SDL defers the release until they finish. Releasing a texture that is still bound and then rendering is undefined: the renderer holds a raw pointer it cannot validate. An unbound id is skipped like any unknown texture. The renderer never releases an external texture, not even in its destructor, so once the Context and the Renderer are gone (as in the example's teardown) releasing it needs no further call.

**One binding per renderer.** A binding lives on the renderer it was made on. Call `registerExternal` only on the renderer currently attached to `ctx`. If you switch renderers with `Context::setRenderer`, call `setExternalTexture(id, nullptr)` on the old one yourself and bind again on the new one: Context tells only the attached renderer (or the next usable one) when an id is destroyed.

**Suspend and device loss.** `Context::deviceLost()` and `resume()` never re-create or release external textures; `resume()` unbinds ids destroyed while the renderer was unusable. After a device loss, every external texture was created on the old device:

- Release them before you destroy the old device, or, if the device is already gone (an owning renderer's `recreateDevice()`, or `wb::App`'s `Lifecycle::DeviceReset`), drop the handles and never pass them to `SDL_ReleaseGPUTexture`. The Destruction rule above does not apply to textures of a destroyed device.
- For each id still in use, create a new texture on the new device (`renderer->device()`) and call `renderer->setExternalTexture(id, newTexture)`.
- Until then the id is skipped like an unbound id.

## 8. Live resize in a host loop

On Windows and macOS the OS runs a modal loop while the user drags a window edge, so your loop is stalled inside SDL's event pump and the window is not redrawn. SDL reports those moments as `SDL_EVENT_WINDOW_EXPOSED` with `data1 == 1`. To draw during them, add an SDL event watch (`SDL_AddEventWatch`) that draws a frame. Watches run on whatever thread pushes an event, holding SDL's watch-list lock, so the watch must act only when all four of these hold, and otherwise return at once and touch nothing:

1. `e->type == SDL_EVENT_WINDOW_EXPOSED && e->window.data1 == 1` (a live-resize expose, never the wake event).
2. `SDL_GetCurrentThreadID() == ownerThread`, the thread that runs your loop. Check this first, so other threads never read your state.
3. `!busy`: your loop is not inside its own `processEvent`, `update`, `prepareFrame`, render or submit step. `busy` is false only inside `SDL_WaitEvent*` / `SDL_PollEvent` and between iterations, so a synchronous expose raised from a widget callback is never handled re-entrantly. Set and clear it with an RAII guard, so an exception cannot leave it set.
4. `!inWatch`: not already inside a watch frame.

When it acts, run `syncWindows`, `ctx.requestRedraw()`, then the whole frame of section 2 (`update` with the real elapsed time, `prepareFrame`, acquire, your passes, `beginFrame`, targets, `render`, submit). Never let an exception unwind through SDL: catch it in the watch and rethrow it from your loop.

This cannot deadlock with worker threads calling `post()`: the wake hook runs after `post()` releases Context's post lock, so no thread holds that lock while it waits for an SDL lock. Only the watch nests the two (SDL's lock, then Context's), so there is a single lock order. `wb::App` implements exactly this (`src/sdl3/app.cpp`); on Linux there is no modal loop and `data1` is never 1, so nothing changes there.

## 9. Owning mode as an alternative

If WidgetBox may own the device and the frame, use `sdl3::Renderer::createOwning()` and `claimWindow`, and let `Context::render()` acquire the swapchains, clear them, record and submit (SDR, VSYNC). Or use `wb::App`, which wraps a Context, a Platform, an owning renderer and the loop (including live resize) in one object; see `examples/hello_world`. Owning mode is not affected by the borrowing hazard: it acquires its command buffer only inside `render()`, after painting, so it needs no `prepareFrame`. 

**Your own picture in an owning renderer.** `renderer->setScene(window, scene)` draws your 3D world under a window's UI, in the renderer's frame and on its device (`renderer->device()`). `setWorldScreen(screen)` keeps the texture of an in-world `WorldScreen`, and `worldTexture(screen.window().id())` gives it to the scene:

```cpp
renderer->setWorldScreen(terminal);
renderer->setScene(window, {
    .prepare = [&](std::uint32_t w, std::uint32_t h) { world.resize(renderer->device(), w, h); },
    .record = [&](const wb::sdl3::SceneFrame& f) {
        world.draw(f.cmd, f.color, f.renderer.worldTexture(terminal.window().id()));
    },
    .deviceLost = [&] { world.release(); },
});
```

The renderer owns the scene's image (`Renderer::kSceneFormat`, the window's size in pixels, sRGB-encoded). The order is world screens, scene, UI, so everything shows the current frame, backdrop blurs included. Neither call works in borrowing mode, where they fail with `SDL_SetError`. The comment of `sdl3::Scene` lists what a callback may do, and the [game UI guide](game-ui.md), section 3, has a whole game on `wb::App`. So a game can start from `wb::App`. Choose borrowing when an engine already owns the device, the window or the frame.

## 10. Child processes (`ProcessLauncher`)

The code module's LSP client starts language servers through core's `wb::ProcessLauncher` interface (`<widgetbox/process.hpp>`; [code module guide](code.md), section 13). `wb::App::processLauncher()` returns the App's; an embedded host makes its own, which needs no SDL subsystem and may be a local:

```cpp
wb::sdl3::ProcessLauncher launcher;  // supported() is false on Android and iOS
auto client = wb::code::LspClient::start(ctx, launcher, wb::code::clangdServer("/work/project"));
```

`start(spec)` launches `spec.args` (`args[0]` looked up on `PATH`) in `spec.workingDirectory` with `spec.environment` added to the C library's environment, and returns a `wb::ChildProcess` with non-blocking pipes (stderr only with `captureStderr`); it may be called from any thread. The launcher is needed only for the call: the child is the caller's. What the host must know (the full list is in `sdl3.hpp`):

- **SIGPIPE.** The first `start()` sets `SIGPIPE` to ignored for the whole process, permanently, when it was still the default (a handler the host installed is kept), so a write to a dead child returns an error instead of killing the process. Children inherit it.
- **SIGCHLD and reaping.** Do not set `SIGCHLD` to `SIG_IGN` or reap children you did not start (`waitpid(-1)`): a child's exit would never be seen.
- **Only the direct child** is killed (by `kill()` and the destructor), never its descendants, so a server started through a wrapper script must `exec` it.
- **Threads.** A `ChildProcess` is for one thread at a time. A host that uses one on a thread of its own calls `releaseThreadResources()` on that thread before it ends (it finishes the child and frees SDL's per-thread state); a wrapper around a `ChildProcess` forwards it. The LSP client's I/O thread does this itself.
- **Teardown.** A child may outlive the App (an LSP client's transport finishing on a detached thread). `wb::App` closes the pipes of every live child right before `SDL_Quit`. **A host that calls `SDL_Quit` itself must destroy its children first**: shut its LSP clients down (`shutdown()`, then run the loop until each is `Stopped` or `Failed`) and destroy them before its Context and before `SDL_Quit`. A client destroyed while its server could not be reaped within the destructor's bounded wait (5 s) finishes that child on a detached thread, which only `wb::App`'s teardown guards against `SDL_Quit`.
- **Wake hook.** The LSP client posts its results from its I/O thread with `Context::post`; a host loop that sleeps needs the wake hook of section 4, or results wait for the next event.

A host that does not use the SDL backend implements `wb::ProcessLauncher` and `wb::ChildProcess` itself (non-blocking `read`, `readError`, `write`, `closeInput`, `kill`, `exitCode`, and the bytes-with-`Closed` rule of `IoResult`), or gives the LSP client an `LspTransport` of its own. Either must stay valid if it outlives the client, the Context and the platform library.

## 11. Memory and haptics

`wb::App` does two things for you that an embedded host does itself, and one it cannot do yet.

**Low memory.** `wb::App` trims on SDL's `LowMemory`. A host that listens for its own low-memory signal (SDL's `SDL_EVENT_LOW_MEMORY`, the toolkit's, the OS's) calls `ctx.trimMemory()` on the thread that owns the Context, between frames, never inside `update`, `prepareFrame` or `render`. It frees the text layouts, the glyph pages the last frame does not draw from, the CPU copies of textures with a reloader (`ctx.setTextureReloader(id, reload)`) and, through `RendererBackend::trimMemory()`, the renderer's layer textures, and it returns a `MemoryTrimReport`. It requests a redraw, and the next frame looks the same. In borrowing mode `sdl3::Renderer::trimMemory()` frees nothing while a frame is open (between `beginFrame` and `render`), so call it before `beginFrame`. Connect `ctx.textureReloadFailed` (`Signal<TextureId>`) if you register reloaders: a reload that fails leaves a transparent texture and emits it once. See the [mobile guide](mobile.md), section 18.

**The native module for your own SDL window.** A host that makes its own SDL window gets what `wb::App` gets from the native module (the system text size and reduced motion, the phone keyboard, and on Android the display density and surviving an activity re-creation) through `sdl3::NativeLink`, with no platform code of its own:

```cpp
wb::native::Platform native(ctx);                 // after the Context, so destroyed before it
native.setWake(platform.wakeHook());
wb::sdl3::NativeLink link(ctx, platform, native); // destroyed before `native`; it detaches its windows
link.attach(main);                                // its SDL window's OS handles, through `platform`
native.refresh();
link.poll();                                      // the first frame gets the density
// each SDL event, after your own handling:
link.processEvent(e);                             // re-reads the settings on focus, theme, content scale (the foreground: at poll())
// each loop iteration, after the events and before ctx.update(dt), also while suspended:
const auto polled = link.poll();
if (polled.lifecycleMissed) { /* do what you do on background, then on foreground */ }
if (polled.reattached) continue;                  // Android: no frame in this iteration
```

On Android, keep polling while the app is in the background: an activity re-creation parks the host inside `poll()`, and the link sets the hint (`SDL_HINT_ANDROID_ALLOW_RECREATE_ACTIVITY`) that lets SDL keep the host. After `reattached`, a GPU window the host claimed itself has a new surface: claim it again before the next frame, and do not block in an event wait before the next `poll()`. Usually the next event pump brings the background events and then waits for the new surface; when a resume reached SDL's lifecycle queue first (the new surface's, or the next re-creation's), the queue has dropped that pause and sends no lifecycle event for the re-creation, and the next `poll()` reports `lifecycleMissed`: do what you do on background and foreground then (wb::App applies the four events itself). The two flags never come in the same poll: when a second re-creation re-attaches before the first one's pair was decided, only the second one's follows. The Vulkan smoke app (`tests/mobile/vulkan_smoke_app.cpp`) does this; the [mobile guide](mobile.md), section 17, has the details.

**Haptics.** The Context has none until you give it a backend. On a phone or a Mac, create the native module (the [mobile guide](mobile.md), section 17) and install its backend:

```cpp
wb::native::Platform native(ctx);
ctx.setHaptics(&native.haptics());    // before the first frame
// ... each frame: native.poll();      // it sends the pending requests (with a NativeLink: link.poll())
// before destroying `native`:
ctx.setHaptics(nullptr);
```

With a `sdl3::NativeLink` (above), call `link.poll()` each frame instead of `native.poll()`: it includes it.

`haptics()` lives as long as the `Platform`, so detach it first. It records at most one request per kind and sends them from `poll()`, so a host that never polls feels nothing. Requests made while the Context is suspended or before a window is attached are dropped. Any other `HapticsBackend` works the same way.

**File pickers on phones.** An embedded host gets the WidgetBox dialog on Android and iOS, not the system picker. `sdl3::FileSystem::showSystemPicker` posts its answer to a Context through a link that only `wb::App` wires (it is internal), so a `FileSystem` the host makes declines every request and `openFileDialog` draws the WidgetBox dialog, as on the desktop. There is no public way to bind a `FileSystem` to a Context. See the [mobile guide](mobile.md), section 19.

## 12. Screen readers

`wb::App` installs the native module's accessibility bridge itself. An embedded host does it after attaching its window to the native module (the same `wb::native::Platform` as for haptics, section 11), and clears it before destroying that `Platform`:

```cpp
wb::native::Platform native(ctx);
native.setWake(platform.wakeHook());
native.attach(main, nativeWindow);                  // a wb::native::NativeWindow (with a NativeLink: link.attach(main))
ctx.setAccessibilityBridge(native.accessibility()); // after attach; null where there is none
// ... each frame, after the events and before ctx.update(dt):
native.poll();                                      // the reader's state and its actions (with a NativeLink: link.poll())
// teardown, before destroying `native`:
ctx.setAccessibilityBridge(nullptr);
```

- `native::Platform::accessibility()` is the bridge on Android, iOS, Windows, macOS and Linux, and null elsewhere, so the same code runs everywhere.
- The Context builds its accessibility tree only while a bridge is set and a screen reader is active, which the native module learns from the OS and applies in `poll()`. A host that never polls never builds a tree, and with no tree the cost is one null check per update.
- The bridge lives as long as the `Platform`: clear it from the Context first, as with `setHaptics(nullptr)`.
- A world screen is reachable through its host window; give it `WorldScreen::setAccessibilityProjection` so its rects are right ([HUD guide](hud.md), section 6b).

The model, custom widgets and the platform mappings are in the [accessibility guide](accessibility.md).
