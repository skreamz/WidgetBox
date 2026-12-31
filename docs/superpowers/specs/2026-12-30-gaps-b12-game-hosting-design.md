# Gap batch 12, game hosting: design

Date: 2026-12-30. Status: approved 2026-12-30. Gaps 32, 42, 45 and 52 of the v1.0 audit. The last
batch; the final gap audit and bug review follow.

## Intent

A game should be able to use `wb::App` and draw its own 3D world under the UI. Today it has to write
its own host: window, device, swapchain, lifecycle, screen readers. `examples/game_ui` carries about
1,700 lines of that, and three more examples each carry about 150 lines to run on Vulkan.

Four things are missing:

| Gap | Missing |
|---|---|
| 32 | `wb::App` cannot draw a game's scene, or render a `WorldScreen` to a texture |
| 45 | `wb::App` runs only on SDL's renderer, not on `wb::vulkan` |
| 52 | Android has to turn a landscape Vulkan app's picture on every frame |
| 42 | `wb::Image` cannot show a texture by name |

## Approaches

- **Hooks on the renderers, with a thin App over them (chosen).** The scene hook belongs to
  `sdl3::Renderer` (owning mode) and `vulkan::Presenter`. The App adds the loop, input and lifecycle.
  An app that uses the Presenter without the App gets the same hook.
- **One hook that hides which graphics API is in use.** We would have to invent a small graphics API.
  A game already has its own renderer and wants the real command buffer.
- **The game draws after the App gives it the swapchain image.** Less copying, but a backdrop blur
  needs the scene as an image, and each game would have to handle rotation itself.

## Decisions

### 1. The scene hook (gap 32)

- `setScene(WindowId, Scene)` on both renderers, with two callbacks:
  - `prepare(size)`, before the command buffer exists: create or resize textures here;
  - `record(frame)`: draw. `frame` has the command buffer, the image to draw into and its size (on
    Vulkan also the view, layout and frame slot).
- **The renderer owns the scene image**, at the window's pixel size. It resizes it, puts it on screen
  and gives it to backdrop blurs. The game brings its own depth buffer and multisampling.
- The image holds sRGB-encoded colour in an 8-bit format, as external textures do today.
- After a device loss the callbacks are told that everything they made is gone.
- **Order in a frame:** world screens, scene, UI. So the in-game terminal and the blur both show this
  frame; the hosts in `game_ui` are one frame behind today.
- The cost is one full-window copy per frame, as in `game_ui` today.

### 2. World screens

- `setWorldScreen(WorldScreen&)` on both renderers. The renderer keeps its texture, draws it when it
  has changed, and gives the texture to the scene through `worldTexture(windowId)`.

### 3. The App's loop for games

- `App::setContinuous(true)`: draw every frame, not only when the UI changes. Still held by vsync and
  the frame limit, and stopped in the background.
- `App::setUpdateHandler(fn(double dt))`: runs before the UI's update, for the game's own step.
- `App::setEventFilter(fn(const SDL_Event&) -> bool)`: sees each SDL event first and may keep it (a
  click that hits the in-game terminal).

### 4. The App on Vulkan (gap 45)

- `AppOptions::renderer = wb::vulkan::appRenderer({...})`, from a new header and a new library
  `widgetbox::app_vulkan`. **An app that does not use it does not grow.** SDL's renderer stays the
  default.
- Options: validation, HDR, SDR white level, preferred device, frames in flight.
- Everything the App does today works on it: several windows, live resize, vsync, device loss, the
  Android and iOS lifecycle, activity re-creation, low memory.
- Several windows need the `Presenter` to handle more than one: new `addWindow` and `removeWindow`.
- `App::renderer()` stays SDL's and is null on Vulkan. `wb::vulkan::rendererOf(app)`,
  `presenterOf(app)` and `deviceOf(app)` give the Vulkan objects.
- With no usable Vulkan the constructor throws `wb::vulkan::Unavailable`. It does not quietly change
  to SDL's renderer, because a game's Vulkan scene could not run there. An app without a scene can
  catch it and start again without the option.

### 5. Pre-rotation (gap 52)

- **`Presenter`: on by default** (`PresenterCreateInfo::preRotate`). The swapchain takes the
  display's own orientation and the UI is drawn turned. The scene is turned when it is put on screen,
  so the game draws upright and need not know.
- **Embedded hosts: `DrawTarget::transform`**, a `VkSurfaceTransformFlagBitsKHR`, `IDENTITY` by
  default. The host passes its swapchain's `preTransform`. `extent` stays the attachment's size.
  Mirrored transforms are refused.
- The upright size is the one the surface reports (the window's own where the surface leaves it
  open). Corrected during the build: this section first said that some drivers report a size that is
  already turned. Android's loader, not the driver, computes it, in the window's orientation, and a
  rule for the other case drew a wrong size after a turn for hosts that never call `resize()`. The
  swapchain is rebuilt only when the size or the rotation has changed, including a half turn, which
  leaves the size the same.
- Clicks, layout, clips, effects and an app's custom shaders keep working in upright window pixels.
- **SDL's renderer cannot do this:** SDL fixes the rotation on Android itself. A landscape phone game
  that wants the saving uses Vulkan. The mobile guide will say so.

### 6. Image by name (gap 42)

- `Image(std::string textureName)` and `Image::setTextureName`. It uses the Context's texture
  resolver, as skins do, with the picture's region and density.
- It follows the name: a later or changed picture shows by itself, and the layout is updated when its
  size changes. An unknown name shows nothing and takes no room.

## Examples

- `game_ui` moves onto `wb::App` for both renderers. Its hosts go; its own scene drawing stays.
- `game_menu`, `effects_gallery` and `skin_gallery` lose their copied Vulkan hosts: `--vulkan` becomes
  one option.
- `scene_editor` drops its copied picture arithmetic for `Image::setTextureName`.
- `embedded` and `vulkan_embedded` stay as they are: they show how to embed without the App.

## Not in this batch

- Drawing the scene straight to the screen without the copy, and rendering it at a lower resolution
  (a game can do that itself and copy up).
- An App whose render thread is separate from its UI thread. Embedded hosts can have one today.
- OpenGL, Direct3D 12 and Metal scenes other than through SDL_GPU.

## Compatibility

Everything is added; no call changes. One behaviour does: **a rotated Android surface now gets a
turned swapchain**, so `Presenter::extent()` can be the transpose of the window. `preRotate = false`
gives today's behaviour. This goes in the release notes.

## Testing

Written first, including:
- pre-rotation: for each quarter turn, the picture turned back must equal the upright one, with
  clips, effects, blurs, a custom shader and a scene;
- the scene hook on both renderers: order, resize, device loss, a throw from a callback, a window
  closed during a frame, and that blur and terminal show this frame;
- the App's own tests run on both renderers, headless where there is no GPU;
- several windows on Vulkan: open, close, tear off, and lose the device with two open;
- Vulkan's validation layer reports nothing in any of these;
- the Android smoke on the emulator, in landscape, for `game_ui` on both renderers;
- an app without Vulkan does not grow by more than the new hooks need, and speed stays within 5 %.

The emulator may not report a rotated surface. If so, rotation on Android is covered only by the
simulated tests, and I add a real-phone check to the hardware checklist.

## Risk

Medium to high. The `Presenter` for several windows and the App's lifecycle on Vulkan are the hard
parts: each gets its own task and review, and the Presenter change comes first. Moving `game_ui` last
proves the whole.

## Left to the builder

The exact fields of the callback structs, how the App talks to a renderer inside, how the turn is
done in the vertex stage, and how the frame's effect passes are split round the scene.
