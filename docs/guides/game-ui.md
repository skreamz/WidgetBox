# Building a game UI

One runnable program puts animation, effects, skinning, game input and the HUD together, `widgetbox_game_ui` (`examples/game_ui`): a main menu, a server lobby, settings, a loading screen, an in-game HUD over a 3D scene, an inventory with drag and drop, a chat, a pause menu over a blurred scene, and a terminal that lives in the 3D world. It runs on the desktop with SDL_GPU or Vulkan, and on Android and iOS. This guide explains the choices behind it. The example is the reference: each section points at the files and line ranges that show the idea, and the pieces it uses are in the guides it links.

Run it from the build directory:

```sh
build/examples/widgetbox_game_ui                   # SDL_GPU, in a window
build/examples/widgetbox_game_ui --vulkan          # the same game on wb::vulkan (exit code 77 without a device, or in a build without widgetbox::vulkan)
build/examples/widgetbox_game_ui --tour            # a scripted walkthrough that logs one "game-tour <step>" line per step
build/examples/widgetbox_game_ui --tour --exit     # the same, stopping when the tour ends (the smoke tests)
build/examples/widgetbox_game_ui --headless        # no GPU: the Context paints, nothing is drawn
```

The flags are in `examples/game_ui/host/options.hpp:4-12`; `--frames <n>` stops after n frames. Keys: WASD move, the left and right arrows turn, dragging with the right mouse button held looks around, Space jump, the left mouse button fires, T or Y chat, E or X the terminal, I or Back the inventory, Escape or Start pauses. `--vulkan` exists only in a build that has `widgetbox::vulkan`; otherwise it logs `game-ui no-vulkan` and exits with 77. On the desktop the theme hot-reloads: save the `game_ui.wbtheme` the app loaded (the working directory's if it has one, else the copy beside the executable, `build/examples/game_ui.wbtheme`) and the look changes within half a second. The source tree's `examples/game_ui/assets/game_ui.wbtheme` reaches that copy when you build (section 7).

The example is split so the library-facing half carries no graphics API. `core/` (the `widgetbox_game_ui_core` library) links `widgetbox::core` only and holds the world, the screens and the flow; its tests run headless. `host/` holds everything that touches SDL, SDL_GPU or Vulkan: three hosts (`host_sdl3.cpp`, `host_vulkan.cpp`, `host_headless.cpp`), the scene renderers and the tour. A game of your own keeps the same line: the UI half knows no renderer.

## 1. The shape of a game UI

One `ScreenStack` holds the screens, and the game is a handful of pushes and pops on it (`examples/game_ui/core/game_ui.hpp:65-71`):

```
Main -> Play -> Loading (1 s of game time) -> HUD (replaces Loading)
Main -> Lobby -> Join -> Loading -> HUD
HUD -> Start or Escape -> Pause -> Resume (pops), Settings (pushes), Quit to menu (popTo main)
HUD or Pause -> Inventory
```

- **The HUD is a screen like the others.** `HudScreen` (`core/screens/hud_screen.cpp:45-205`) is a `Canvas` that places its parts by anchors: the world anchor layer and the transient layer under everything, then the crosshair, the bars, the compass, the minimap, the ammo, the chat, the prompt bar and, on top, the touch controls. It replaces the loading screen when loading finishes (`stack.replace<HudScreen>`, `GameUi::update`, `core/game_ui.cpp:299-300`), so a quit to the menu finds no loading screen under it.
- **Overlays are screens too.** The inventory and the settings screen are pushed over it and cover it: `ScreenStack` hides the screens under a covering top. The pause menu is pushed with `ScreenOptions{.coversBelow = false, .enter = kFade, .exit = kFade, .pauseBelow = true}` (`GameUi::openPause`): it is translucent, so the HUD stays painted under its blurred scrim, frozen (its time scale 0) and taking no input, and it fades in and out while every other screen slides (the stack's one `setTransition`). See "Screen options" below.
- **The HUD keeps its own text size.** The menus follow the system text size where the platform does (Android's font scale, iOS's Dynamic Type); the HUD, laid out for fixed glyphs as games often are, calls `setFixedTextSize(true)` on itself and on its terminal's window root, so neither follows it ([mobile guide](mobile.md), section 16).
- **`GameUi` owns the flow.** It builds the textures once, applies the theme, owns the stack and moves between screens (`core/game_ui.hpp:88-216`). The hosts talk to it through a few calls: `update(dt)`, `top()`, `terminalWindow()` and `routeTerminalPointer()`.
- **Screens set no colours.** They create widgets and give them tags; the theme file does the rest (section 6).

### Screen options: replace, translucent and pausing screens

Each screen can carry its own `wb::ScreenOptions`, given with `pushWith<T>(options, args...)`, `push(widget, options)`, `replaceWith<T>(options, args...)` or `replace(widget, options)`. `ScreenOptions{}` is a plain push, and `push<T>(args...)` and `push(widget)` keep behaving as they always did.

```cpp
const wb::ScreenTransition kFade{wb::ScreenTransition::Kind::Fade, 0.2f};
stack.push<LoadingScreen>();
// ... when loading ends: one transition, one popped and one pushed, the depth unchanged.
stack.replace<HudScreen>(world);
// A pause menu over the HUD: the HUD stays drawn, gets no input, and is frozen.
stack.pushWith<PauseMenu>(wb::ScreenOptions{.coversBelow = false, .enter = kFade, .exit = kFade,
                                            .pauseBelow = true});
```

- **`enter` and `exit`.** A push or a replace plays the new screen's `enter`, a `pop()` or `popTo()` the leaving screen's `exit`; a screen that names none gets the stack's `setTransition`. `ScreenTransition::from` picks the side a `Slide` comes in from (`SlideFrom::Right`, `Left`, `Top` or `Bottom`); a pop slides the screen back out towards the same side.
- **`replace`.** `replace<T>(args...)` and the other forms swap the top screen for a new one with a single transition: `popped` fires for the old top, then `pushed` for the new one. The old top exits as a popped one does (a created screen is destroyed after its exit). On an empty stack it is a push; a widget already on the stack is refused. A replace during a running transition finishes that transition first, as push and pop do.
- **Translucent screens (`coversBelow = false`).** While such a screen is the top, the screens below it, down to and including the first that covers, stay visible, laid out and painted. They take no pointer input and no focus; back and focus stay on the top screen. Popups and menus anchored in them close after the next layout pass, as they do under a covering screen, so a dropdown left open on the HUD does not float over the pause menu or take its back; one that code opens there later (a timer, a network callback) closes the same way. A screen's popups also close as soon as it starts exiting in a Fade or Slide. Two translucent screens in a row keep everything painted down to the first covering screen. Pushing a covering screen over them hides them again (at the end of its transition), and popping it shows them again.
- **Pausing (`pauseBelow = true`).** A pausing screen freezes every screen below it, shown or hidden: a pause menu pushed over the inventory freezes the game the inventory hides too. They get `setTimeScale(0)` (see the [animation guide](animation.md)): their ticks, `onTick`, animations and theme transitions stop while it is on the stack above them, also under another translucent screen pushed over it (a "Quit?" confirmation). Each gets its previous time scale back when no pausing screen is above it any more (the pausing screen left by pop, popTo or replace). A frozen screen that leaves the stack itself (popped by `popTo`, removed or hidden by other code, moved away) gets its scale back first, so its exit animation still ends. A non-zero scale the screen's owner set while it was frozen is kept.

The screens are ordinary widgets: `TableView` for the lobby, `GridCell` slots with drag and drop for the inventory, `ButtonPrompt` rows for the prompts, `ValueBar`, `Counter`, `Minimap`, `Compass`, `TransientLayer` and `WorldAnchorLayer` from the [HUD guide](hud.md), and `ScreenStack`, `TouchControls` and the presets from the [game input guide](game-input.md).

## 2. Who owns input: the game or the UI

A game has two consumers for one keyboard: the player and the widgets. The example gives it to exactly one of them at a time, with one rule (`core/game_ui.cpp:240-242`):

```cpp
bool GameUi::gameInputActive() const {
    return top() == ScreenId::Hud && hud_ && !hud_->chat().isOpen() && !hud_->terminal().hasFocus();
}
```

The game reads input only while the HUD is the top screen, the chat is closed and the in-world terminal does not have focus. In every other state the UI navigates as usual: the chat's text field gets the keys, the terminal's focused button gets the pad's A, a menu moves its focus. The rest of the ownership follows from that rule:

- **The HUD is the window's modal while it is the top screen** (`syncModal`, `core/game_ui.cpp:177-183`, run when a screen is pushed or popped), so nothing else is focused and a D-pad press does not move an invisible focus ring. It leaves the modal stack when another screen goes over it, so the new screen can take focus; under the translucent pause menu the HUD stays shown, so this pop is what frees the focus (a hidden modal leaves the stack by itself). `leaveHud()` (`core/game_ui.cpp:185-194`) closes the chat, takes focus out of the terminal, cancels its pointers and drops held keys first.
- **The actions are commands, bound to the HUD's scope** (`addCommands` and `bindHud`, `core/game_ui.cpp:78-127` and `167-175`). Each action (`Action::Fire`, `Use`, `Chat`, `Inventory`, `Pause`) is a `wb::Command` with a key and a pad button, moved to `ShortcutScope::of(screen)` when a HUD is pushed, so it fires while the HUD is the modal with nothing focused, or while focus is inside it (the chat's field). Pause is Start, Escape or `Key::Back`; the inventory is the pad's Back button or I; chat is Y or T; fire is the right trigger or the touch Fire button; use is X or E. Each command's updater disables it when it does not apply (`actionApplies`): fire, chat and use need `gameInputActive()`, so pressing T inside the chat field types a "t" and does not reopen it. The HUD's prompt bar is made of `ButtonPrompt(command)`s, so a rebound button shows there at once.
- **The settings screen rebinds the pad buttons** (`core/screens/settings_screen.cpp`). The Controls page has a row per command: a `BindingButton` and the key, which stays fixed. Activating the button captures the next pad button or trigger, Back included (the capture times out after 3 s instead, and the button says so), and `CapturedInput::button()` becomes the command's button (`Command::setGamepadButton`); if another action had that button, the two swap. The key is a `ButtonPrompt(Shortcut)`. Each `BindingButton` follows its command's `changed` signal. The game saves nothing to disk, so bindings last as long as the `GameUi`; a game that saves them writes `wb::gamepadButtonName` and reads back with `wb::parseGamepadButton`.
- **A shot fired from a pad rumbles it** (`GameUi::update`): `ctx.rumble(*ctx.activeGamepad(), ...)`, only while a pad is the input family. With no pad, or no platform, nothing happens.
- **The HUD turns keys and sticks into a `PlayerInput`** (`HudScreen::heldInput`, `core/screens/hud_screen.cpp:310-325`): WASD and the left stick give `move`, the arrow keys and the right stick give `turn`, a right-button mouse drag gives `look` (at the touch pan's rate), the left mouse button gives `fire`, Space or the touch Jump button gives `jump`. `GameUi::update` reads it only while `gameInputActive()` is true and calls `releaseInput()` otherwise (`core/game_ui.cpp:307-314`), so a key held while the chat opens cannot stay "down".
- **The camera is a touch surface under the HUD** (the camera surface at the top of the `HudScreen` constructor in `core/screens/hud_screen.cpp`). A `Panel` tagged `camera` fills the screen under everything and carries two recognisers: a one-finger `PanRecognizer` (a drag looks around, 0.005 rad per unit, a drag down looks down) and a `PinchRecognizer` (zoom: the field of view narrows by the pinch's scale over its last value, since `PinchGesture::scale` is cumulative from 1). A finger that lands on the stick, a button or the chat never reaches them (those consume their Down), so the stick and the camera work at once with two fingers. The recognisers ignore the mouse (`setAcceptsMouse(false)`): it looks with its right button held, in `HudScreen::handleEvent`, so its left button stays free to fire and to click the terminal; and the look and zoom are applied only while `gameInputActive()` is true. The surface must stay clear: the theme has a rule `Panel.camera { background: transparent; border-width: 0; padding: 0; radius: 0 }` (`assets/game_ui.wbtheme:188`), without which a `Panel` paints an opaque surface over the whole scene. The [gestures guide](gestures.md) explains the arbitration: the camera's pan and pinch are linked, so a second finger during a look starts the zoom and the look continues.
- **The world keeps ticking while the HUD is the top screen**, even with the chat open or the terminal focused; only the player's input is gated. An online game does not stop for chat. Pausing (the HUD no longer being the top screen) freezes it, because `update` returns before `world_.update` (`core/game_ui.cpp:302-305`); the pause menu's `pauseBelow` freezes the HUD's own widgets (its ticks, animations and transitions) the same way. `dt` is clamped to `GameWorld::kMaxDt`, so a resume from the background cannot jump the clock.
- **Android's system Back is bound to pause** (`Key::Back`, `core/game_ui.cpp:171`), and the HUD does not pop, so a Back on the HUD opens the pause menu instead of falling through to the system action ([mobile guide](mobile.md), section 6).

Tests: `tests/examples/game_ui/test_input.cpp` drives each state with queued events.

## 3. Embedding under your scene

The example draws its own 3D scene and puts WidgetBox over it, in the same command buffer, as an embedded host. The two hosts have the same shape but not the same order. In both, the first step is the same: `GameUi::update(dt)`, then `Context::update(dt)`, so the world, the HUD's sync and the animations have run before anything is recorded.

**SDL_GPU host** (`host/host_sdl3.cpp`: the comment at its top, and the frame in the main loop of `runSdl3`). A borrowing `wb::sdl3::Renderer` draws the UI ([embedding guide](embedding-sdl3.md), section 2):

1. `GameUi::update`, `Context::update`, `Context::prepareFrame()`. Every texture the frame needs exists before the command buffer does: the scene's images and the terminal's texture are resized here, because a texture created while the host's command buffer is open is a renderer warning.
2. Acquire the command buffer.
3. The terminal pass, when `needsRender()`: `setTarget(terminal window, {terminal texture, clear = true})`.
4. The scene pass into `sceneColor`, which samples the terminal texture.
5. A blit of `sceneColor` to the swapchain.
6. `setTarget(main window, {swapchain, clear = false, sceneTexture = sceneColor})`. The pause menu's backdrop blur samples `sceneTexture`, so it blurs this frame's scene.
7. `Context::render()`, then submit, then `markRendered()` on the terminal.

**Vulkan host** (`host/host_vulkan.cpp`: the comment at its top, and the frame in the main loop of `run`). The embedded `wb::vulkan::Renderer` records into the host's own command buffer ([Vulkan guide](vulkan.md), sections 3, 7 and 8):

1. `GameUi::update`, `Context::update`, `Context::render()`, `Renderer::takeFrame()`.
2. Wait on the slot's fence, acquire a swapchain image, record: `prepare(frame, cmd, slot, PrepareInfo{.scenes = {{main window, scene view, extent}}})`, then `renderToImage` for the terminal when its content changed, then the scene pass, a blit to the swapchain image, and the main pass `draw(frame, main window)`, loaded and not cleared.
3. Submit and present.

**The one-frame lags, and why they are fine.** Each host has one:

- On SDL_GPU the terminal is rendered by `Context::render()` after the scene pass, so the quad shows last frame's terminal. On Vulkan the terminal is rendered before the scene pass, but the image made this frame is not sampled until the next (the first frame of a new image would read uninitialised texels): `terminalFresh` in the frame of both hosts.
- On Vulkan, `prepare` runs before this frame's scene pass, so the pause menu's backdrop blur sees frame N-1's scene (the comment at the top of `host_vulkan.cpp`). Nothing about a blurred, darkened backdrop shows a one-frame difference, and a second scene pass would cost far more.

An in-world screen is a surface the player looks at from a distance, so its content trailing by 16 ms is invisible, and it keeps the host's order simple: no pass needs another pass's output from the same frame. If you need the content to be current, render the terminal first and accept an extra pass ordering constraint.

**`wb::App` can do this too.** Its renderer draws your scene under the UI (`Renderer::setScene`) and keeps the textures of your world screens (`Renderer::setWorldScreen`, `worldTexture`), in the order world screens, scene, UI, so all of them show the current frame. `setTarget` is ignored there. A Vulkan `Presenter` has the same three calls and the same order ([Vulkan guide](vulkan.md), section 9). The example is still an embedded host, which draws both itself.

**y-up on SDL_GPU.** Vulkan's clip space has y down; SDL_GPU's has y up on every backend (SDL flips the Vulkan viewport itself). The SDL host therefore flips y in the scene's uniforms only (`sdlClip`, `host/scene_sdl3.cpp:25-32`) and draws counter-clockwise faces front with back-face culling. `projectPoint` and the camera's rays keep the Vulkan convention, which is the one WidgetBox's UI uses, so anchors and clicks need no flip.

## 4. One camera for the scene and the HUD

The scene and the HUD must agree on where a point is, or the name plates float next to the enemies. The example has one `Camera` (`core/math.hpp:30-41`) and builds everything from it:

- `Camera::viewProj(viewport)` is the scene's matrix; the shaders use it.
- `projectPoint(viewProj, point, viewport)` (`core/math.cpp:111-124`) is the HUD's. It divides by `|w|`, so a point behind the camera keeps its side and says `behind = true`; a point that cannot be projected, or comes out non-finite, is `nullopt` and its anchor hides. `distance` is the view depth, which drives distance fade.
- `makeProjector(camera, viewportFn)` (`core/math.cpp:127-132`) wraps it as the `wb::WorldProjector` the anchor and transient layers take. It reads the camera and the viewport at each call, so a window resize or a camera move needs no rebuild. The HUD passes `window()->layoutSize()` as the viewport (`core/screens/hud_screen.cpp:47-52`).

Because the projection is a fraction of the window, the 3D view must fill the window, as it does here; if yours fills part of it, map your fraction into the window's (the [HUD guide](hud.md), section 1).

`HudScreen::sync` (`core/screens/hud_screen.cpp:240-301`) is the per-frame order: set the bars and counters, move the minimap and compass to the player, move each plate with `setAnchorPosition`, `reproject()`, spawn damage numbers and flash the crosshair's hit marker, `reproject()` the transients, then set the crosshair's spread from ground speed. The world's coordinates are x/z on the ground with y up, so the minimap and compass get `(x, z)`; see the [HUD guide](hud.md), section 5, for the plane convention.

The **crosshair** is `wb::Crosshair` (`include/widgetbox/crosshair.hpp:11-31`), a centred, screen-anchored widget with four shapes, a spread for weapon bloom and a hit marker. The HUD places it on the middle of the window (`core/screens/hud_screen.cpp:125-127`) and drives it from `sync`.

## 5. The in-world terminal: render to texture and ray input

The terminal is a `wb::WorldScreen` (`core/screens/hud_screen.cpp:215-232`): a 320 x 200 window of widgets (a title, a status label, an "Open gate" button) rendered at 2 pixels per unit, so its texture is 640 x 400 (`pixelSize()`). Both hosts size their terminal image from `pixelSize()`, not from a constant, so a larger user scale or a different `pixelsPerUnit` cannot clip it.

**Render.** The host draws the screen's window into a texture it owns whenever `needsRender()` says its content changed, and calls `markRendered()` after (section 3 shows where in each frame). The scene then samples that texture on a quad. The texture belongs to the host: it is created with the renderer's colour-target and sampler usage, re-created when the screen's pixel size changes (`invalidateRender()` forces the first draw), and kept alive until the frames that sample it have finished.

**Ray input.** The host turns a mouse or finger event into a camera ray (`Camera::rayThrough`), the world turns the ray into the terminal's uv (`GameWorld::hitTerminal`, `core/world.cpp:151-163`: a ray-quad intersection, with u across and v down in `Projection::viewport`'s convention), and `GameUi::routeTerminalPointer` feeds the uv to the screen. `routeTerminalRay` (`host/main.cpp:57-63`) is those three steps, shared by all hosts, and `routeTerminalEvent` (`host/main.cpp:65-90`) is the SDL hosts' whole share: it turns the mouse's motion and left button, and each finger's down, motion, up and cancel, into that call, naming the pointer (`TerminalPointer`: the mouse, or a finger by its SDL id). `routeTerminalPointer` (`core/game_ui.cpp:253-291`) holds at most one press and remembers whose it is:

- A press whose ray hits sends `pointerMove(uv)` and `pointerDown()` and, if the screen does not have focus yet, closes the chat, releases the held input and calls `enterFocus()`. From then on `gameInputActive()` is false and the game gives up the keyboard, so Escape or B leaves the terminal and the game has input again.
- That pointer's motion and release are the terminal's wherever they land. A release off the quad still ends the press, so a button is never stuck.
- Everything else is the main window's, even over the quad: a press that misses, the motion and release of a press the terminal did not take (so letting go of the fire button over the terminal stops firing, and the touch stick dragged across it lets go), and every other pointer's events while the terminal holds a press (so a second finger's lift is never taken for the terminal's). The mouse's motion with no press held moves the terminal's hover (a miss is `pointerMove(nullopt)`, a Leave) and still reaches the main window.
- It returns true when the terminal took the event; the host then does not pass it on to the main window. Presses over a HUD control (the touch controls with their hit slop, the open chat, as `Window::widgetAt` finds them) are a miss for the terminal (`HudScreen::controlAt`, `core/screens/hud_screen.cpp:207-213`), so the Fire button over the terminal still fires.

`enterFocus()` redirects the keyboard and gamepad input to the screen (`Context::redirectInput`), which is why E or X with the player near the terminal (`HudScreen::kTerminalReach`) is "use". Text input and IME for a world screen are not routed; the example's terminal has none.

## 6. Skins, animation and effects as theme data

The look is `assets/game_ui.wbtheme` (198 lines), found where `sdl3::readFile("game_ui.wbtheme")` finds it, so one name works on every platform (`setTheme`, `host/main.cpp:92-129`; section 7). Its header documents the tags the screens apply (`assets/game_ui.wbtheme:1-27`). The code names a widget; the theme decides what it looks like:

| Idea | Where in the theme |
|---|---|
| A nine-slice skin | `Panel.panel, Panel.pause-card, Panel.detail, Panel.chat` use `game/panel`; `Button.menu-button` uses `game/button` and `game/button-focus` (`:83-87`, `:116-129`) |
| A staggered entrance | `@animation menu-in` and `Column.menu { on-appear: menu-in }` (`:36-43`, `:76`) |
| A pop-in | `Panel.pause-card { on-appear: pop-in }` (`:45-50`, `:77`) |
| A flipbook | `Panel.coin`, 8 frames of 32 x 32 at 12 fps (`:131-136`) |
| A shine sweep | `Label.title { shine: ... }` (`:109-113`) |
| A backdrop blur | `Panel.pause { backdrop-blur: 14 alpha(black, 25%) }` (`:90-95`), over the translucent `pause-card` |
| A wobble and a pulse by state | `ValueBar.hud-health-low { wobble: 2 6 3 }` (`:176`), `Counter.hud-ammo-low { pulse: 8 3 }` (`:186`) |
| Readable text over the scene | `text-outline` and `text-shadow` on the HUD counters, `Label.hud-quest` and `TransientLayer.damage` (`:180-185`, `:195-196`), drawn with the glyphs, no effect layer |
| A dissolve | `.dissolving { dissolve: ... }` (`:159`), driven by the `dissolve-out` animation |
| Bar parts | `ValueBar.hud-health::fill`, `::lag`, `::gain` (`:169-171`) |

How the code selects a state: `HudScreen::sync` changes a tag only when a threshold is crossed (`hud-health` to `hud-health-low`, `hud-ammo` to `hud-ammo-low`), and the theme's rule for the new tag turns the wobble or pulse on. Tags change rarely, so restyling is rare. `dissolve-out` and `chat-fade` are played by name from code (`theme.animation("dissolve-out")`) because their start is an event, not an appearance.

The images are generated at run time (`core/textures.cpp`: the panel, button, slot, item atlas, coin and map) and given to the context through a texture resolver (`ctx.setTextureResolver(textures_.resolver())`, `core/game_ui.cpp:39`), so the theme says `texture("game/panel")` and an engine's asset system could answer the same names. Create them once per `GameUi`, never per play session: textures belong to the context.

The guides for each effect: [theming](theming.md), [skinning](skinning.md), [animation](animation.md) and [effects](effects.md).

## 7. Shipping assets: `wb_add_app ASSETS`

The theme is an asset, and a phone has no working directory to put it in. `wb_add_app(... ASSETS <dir>)` is how the files under `<dir>` reach `wb::sdl3::readFile` and `App::loadTheme` by relative path on every platform. The example's target (`examples/CMakeLists.txt:25-28`):

```cmake
wb_add_app(widgetbox_game_ui SOURCES ... BUNDLE_ID org.widgetbox.gameui
           ASSETS ${CMAKE_CURRENT_SOURCE_DIR}/game_ui/assets)
```

`assets/` holds `game_ui.wbtheme` and the compiled scene shaders under `shaders/` (`<source>.spv`, `.msl` and `.dxil`); the hosts read the shaders as `readFile("shaders/scene_sdl.vert.spv")` and so on.

| Platform | What `ASSETS` does |
|---|---|
| Desktop | `<dir>` is copied next to the executable (`cmake/WidgetBoxApp.cmake`, the desktop branch of `wb_add_app`) by the target `<t>_assets` whenever an asset changes, and by a POST_BUILD step on each relink. `readFile` tries the working directory first and then the executable's directory (`src/sdl3/platform.cpp:68-78`) |
| iOS | Each file is a bundle resource and keeps its relative directory under `Resources` |
| Android | APK assets, declared in Gradle, not CMake: the app's entry in `wbApps` gets `assets: '<dir>'`, which `platform/android/app/build.gradle:90-94` adds to `sourceSets.main.assets.srcDirs`. Gradle merges assets before the native build, so CMake cannot feed it |

On Android and iOS a relative path that SDL does not know as a file is tried as an APK asset or a bundle resource, which is what lets one `readFile("game_ui.wbtheme")` work everywhere. The [mobile guide](mobile.md), section 2, has the details and the steps for your own Gradle project. An `ASSETS` directory that does not exist is a configure error that names the target.

**Hot reload is desktop only.** The desktop hosts look for `game_ui.wbtheme` in `readFile`'s order (the working directory, then beside the executable) and give `GameUi` the path they found, with `ThemeFileOptions::watch` on and the default reader (`GameUiOptions::themePath`, `core/game_ui.hpp:35-45`), so saving *that* file reloads the theme, and each reload's diagnostics are logged. The copy beside the executable is refreshed from `examples/game_ui/assets/` only by a build, so to see edits live without building, edit that copy (or run from a directory holding your own `game_ui.wbtheme`) and carry the changes back to the source tree; a build that sees a changed source asset, or a relink, copies the whole source directory over it, so edits to any copied file are lost then. On a phone the theme is read once from the package (`GameUiOptions::themeText`) and does not change.

**Limits of the desktop copy.** `ASSETS` copies into the executable's directory, and apps built into one output directory share it: two apps with a same-named asset overwrite each other's copy (the last copy wins), so give each app's assets distinct names or a subdirectory of their own. There is no install rule: an installed app does not get its assets, so install them beside the executable yourself.

## 8. Mobile: lifecycle, rotation, touch controls and presets

The same program runs on phones, with these pieces ([mobile guide](mobile.md), sections 3, 5 and 12):

- **Lifecycle.** The hosts own their loop, so they handle the lifecycle themselves with an `SDL_AddEventWatch` (`lifecycleWatch` in `host/host_sdl3.cpp`): on `DID_ENTER_BACKGROUND` the watch pauses the renderer and, on the thread that owns the device, waits for the GPU before returning (iOS kills an app that submits work after that). The loop applies `Context::suspend()` and `resume()` in order (`suspendNow` and `resumeNow` in `runSdl3`) and logs `game-ui resumed screen=<s> focus=<w>`, so a resume can be checked to land back on the HUD. Events are counted, not coalesced: on Android one event pump can deliver a background and a foreground together. The Vulkan host additionally destroys and re-creates its swapchain and surface (the comment at the top of `host_vulkan.cpp`), and treats `VK_ERROR_SURFACE_LOST_KHR` as expected (`SurfaceGone`, `surfaceCheck`, `kSurfaceLostFrames`): it lets go of the swapchain, skips frames until the background event, and fails only if none comes within `kSurfaceLostFrames`.
- **The native module.** Both hosts make their own SDL window, so they attach it to `wb::native::Platform` through `sdl3::NativeLink`, the route for any host that does (the [mobile guide](mobile.md), section 17): `attach(main)` once, `processEvent(e)` for each SDL event (the settings refresh on focus; the link's own watch takes the foreground), and `poll()` every loop iteration, also while suspended. That brings the system text size and reduced motion, the phone keyboard and, on Android, the display density as the window's scale (a display-size change re-scales the UI at once) and the park through an activity re-creation: Android has the host wait inside `poll()` while the activity is replaced, so a host that stopped polling in the background would be ended instead, and the link sets the hint that lets SDL keep the host. The iteration whose `poll()` reports `reattached` draws nothing (`game-ui activity re-created`); the SDL3 host then claims its window again (a new surface), the Vulkan host gets a new surface and swapchain from SDL's background and foreground, and the first frame drawn after it logs `game-ui frame-after-recreation`. When the next `poll()` reports `lifecycleMissed` (a resume reached SDL's lifecycle queue before the host's event pump, so SDL sent no background or foreground for the re-creation), each host counts one background and one foreground itself, which runs the same suspend and resume (and on Vulkan the swapchain and surface rebuild) as a pair from its watch. The Android smoke re-creates each host twice while the tour holds for the rotation: once as it comes, once with the release held until SDL has resumed the new activity, which forces `lifecycleMissed`. The example carries no JNI or other glue for it; the `native::Platform` is declared after the Context and the link after it, so the link (which detaches the window) goes first, then the `native::Platform`, both before the Context and the SDL window.
- **SDL 3.4.18's surface-lost-during-recreate case.** SDL re-creates its `VkSurfaceKHR` only after an acquire or present reports the surface lost, not when the swapchain's re-creation does. So after Android destroys the surface around a return from HOME, every later acquire can fail on the dead surface. The SDL host releases and claims the window again before the frame's command buffer (`reclaimWindow` in `runSdl3`), which gives SDL a new surface. This path was added from an emulator trace; it has not been seen firing on a device.
- **Rotation.** A rotation is a new pixel size and new safe insets, and the UI lays out again with no code. Both hosts resize their scene images from the window's pixel size before recording, and the SDL host draws the UI alone, never a stretched scene, when its swapchain is a frame behind a resize (`host.scene->resize` and `sceneFits` in `runSdl3`). The tour's `resized` step checks it.
- **Camera gestures.** One finger on empty HUD space looks, two pinch to zoom (section 2); desktop and iOS tours log `game-tour hud camera ...`, and the Android tour runs `hud lifecycle resized camera fired`, with the camera after the lifecycle and rotation steps so the HOME and rotation flow is unchanged.
- **Touch controls.** `TouchControls` holds a `VirtualStick` (driving the virtual pad's left stick, so it also moves focus in menus), a Fire `TouchButton` (its press runs the fire command, as a real pad's trigger does) and a Jump `TouchButton` (`core/screens/hud_screen.cpp:173-196`). Fire and Jump sit side by side under the right thumb with `Slide::Transfer`, so the thumb slides from one to the other without lifting, and each has a 12-unit hit slop. The stick keeps both axes (`StickAxes::Both`): the player strafes as well as walks. Fire stays digital: the weapon fires or not, so an analog trigger axis would add nothing. They show only in the Touch input family. `wb::App` starts mobile apps in it, but this example owns its loop and does not set it, so the controls appear with the first touch (a touch Down switches the family); a real gamepad button or a hardware key switches it away again and they hide.
- **Presets.** The settings screen's "Scale preset" row calls `ctx.setScalePreset` with `desktop()`, `tv()`, `handheld()` or `phone()` (`core/screens/settings_screen.cpp:72-84`), and the UI scale slider multiplies `userScale`. The phone preset gives 48-unit minimum targets, and every screen is checked against it: the lobby's table has a fixed preferred height so the filter row does not get squeezed below the minimum.
- **Landscape.** The app requests no orientation; the Android CI smoke turns the emulator to landscape before it starts the tour. The lobby has fixed columns that are wider than a portrait phone, so in portrait the table pans: degraded, not broken, and not tested on a device.

## 9. Performance: what allocates and what is measured

The budget is the HUD guide's: 1 ms of CPU a frame for update, prepare and render ([HUD guide](hud.md), section 7). Counted work and allocations are tested; time is never asserted in a test.

- **Nothing per steady-state frame** on the core side: `tests/examples/game_ui/alloc_hud.cpp:29` runs the live HUD (30 warm-up frames, a full magazine of aimed hits so every ammo digit and the low band are shaped, a reload, 400 more frames to pass an orbit) and then measures 120 frames of `world.update`, `SceneFrame::build`, `GameUi::update`, `Context::update` and paint with a counting allocator. `tests/examples/game_ui/alloc_scene.cpp:8` does the same for `SceneFrame`, which is a fixed-capacity draw list: `build` allocates nothing and drops draws past `kCapacity` (64).
- **What does allocate:** building screens (a push), adding anchors and markers, the first shaping of each new string or size (the text cache), and loading the theme. Name plates fade with distance but do not scale, because a scaled plate's text would be shaped again at each raster step it passes through.
- **What costs GPU time, measured as passes:** SDL_GPU has no timestamps, so the tour logs `Renderer::stats()` deltas per step. The damage numbers' outline and shadow (`text-outline`, `text-shadow`) are glyphs of their own in the text atlas, drawn with the numbers, so they cost no pass. The pause menu's backdrop blur costs one backdrop capture and two blur passes per frame; it is the first place to look on a phone.
- **On CI** the emulator renders in software (SwiftShader), where the blur runs about one frame a second, so the Android smoke runs the game at half the display's size and density (layout is density-scaled, so it is unchanged). Native-resolution behaviour on a device is not covered there. See the [mobile guide](mobile.md), section 9, for what the smoke checks.

The tests to read are `test_flow.cpp` (the screens and their transitions, including that a pause push relayouts only the pause screen, that the HUD under the pause menu stays painted and frozen while the menu fades in, that the HUD replaces the loading screen, a pull-to-refresh on the lobby, and the `Context::feedback` sequence of a keyboard walk of the main menu), `test_hud.cpp`, `test_input.cpp`, `test_inventory.cpp`, `test_chat.cpp`, `test_theme.cpp` (the theme loads with no diagnostics and every named texture resolves) and `test_scene.cpp`, all in `tests/examples/game_ui/`; the smoke ctests are `example_game_ui_smoke` (headless), `example_game_ui_sdl3_smoke` and `example_game_ui_vulkan_smoke`.

## 10. Timers

Timers run on the app clock, `Context::time()`: the sum of the `dt` passed to `update()`, real elapsed time. No time scale touches them, so a paused game (a frozen subtree, such as the screens under a `ScreenOptions::pauseBelow` screen, or `Animator::setTimeScale(0)`) still runs its menus' timers; per-frame work that should pause with the game belongs in a widget tick or the game's own update instead. A timer fires inside `update()`, never in layout or paint, and firing does not request a redraw by itself.

- **One-shot.** `ctx.addTimer(seconds, fn)` runs `fn` once, in the first update at or past its due time, and returns a `TimerId` for `cancelTimer`.
- **Repeating.** `ctx.addRepeatingTimer(interval, fn)` runs `fn` every `interval` seconds until `cancelTimer` (also from inside `fn`). It does not drift: each due time is the last one plus the interval, not the fire time plus the interval, so a clock that ticks every second stays on the second whatever the frame rate. After a long stall (a large `dt`) it fires once and skips the periods it missed; it never fires twice in one update. An interval that is not positive and finite returns `TimerId::Invalid`.
- **`wb::Timer`** (`widgetbox/timer.hpp`) owns one schedule and cancels it in its destructor, so a screen that owns a `Timer` member can be destroyed with the timer pending. `start(seconds, fn)` and `startRepeating(interval, fn)` replace whatever was scheduled; `stop()`, `active()` and `remaining()` do what they say. It is move-only, and a moved-from `Timer` is stopped. The callback may stop, restart, move or destroy its own `Timer`. A `Timer` must not outlive its Context.
- **Debounce.** `start` replaces whatever was scheduled, so calling it from the `changed` handler on every change makes the work run once, `delay` seconds after the last change:

```cpp
// search_ is a wb::Timer member of the screen, constructed with the Context.
field_->changed.connect([this](const std::string&) {
    search_.start(0.3, [this] { runSearch(field_->text()); });  // replaces the pending one
});
```

  `restart()` starts the last schedule again from now with the same delay and callback; it does nothing on a `Timer` that was never started, so use it only once a first `start` has set the schedule.

`Context::timeUntilNextTimer()` includes every pending timer, repeating ones and `wb::Timer`s too, so a host that sleeps until it (as `wb::App` does) wakes for them on time.

## 11. Sounds and feedback

The toolkit plays nothing, but it tells you each moment a sound (or a rumble, or a flash) belongs to: `Context::feedback` is a `Signal<UiFeedback, Widget*>`, emitted once per moment with the widget concerned (the button, the popup, the screen). Connect it once and map the moments to your own sounds; there is no backend class to write.

```cpp
ctx.feedback.connect([&](wb::UiFeedback f, wb::Widget*) {
    switch (f) {
    case wb::UiFeedback::Hover:
    case wb::UiFeedback::FocusMove: audio.play(tick); break;
    case wb::UiFeedback::Activate:
    case wb::UiFeedback::Toggle: audio.play(click); break;
    case wb::UiFeedback::Step: audio.play(step); break;
    case wb::UiFeedback::Back:
    case wb::UiFeedback::Close: audio.play(whoosh_out); break;
    case wb::UiFeedback::Open: audio.play(whoosh_in); break;
    case wb::UiFeedback::Error: audio.play(buzz); break;
    }
});
```

- **Hover:** a mouse or pen enters an enabled widget that takes activation (a button, a menu item, a focusable control), from outside it, because the pointer moved. Content scrolled, flung or animated under a resting pointer, and a widget revealed under it when a popup or menu closes or a screen is pushed, take the hover state but emit no Hover, so a wheel scroll through a list of buttons does not tick for each one. Touch never hovers.
- **Activate:** a button, a menu item or an item view's row is activated (a click, Enter, Space, A, or a dialog's Enter on its default button), or the user picks an entry of a Dropdown or ComboBox (by pointer, keyboard or gamepad; the widget is the Dropdown or ComboBox, and the Activate comes before its list's Close). Choosing from code (`setSelected`, `setCurrentIndex`) emits nothing.
- **Toggle:** a Checkbox, Radio, Switch or checkable Button changes by the user. A checkable button emits Toggle, not Activate.
- **Step:** a Slider or NumberField moves by the user: one per key press (PageUp's ten steps included), and during a drag or scrub of a stepped one each time it lands on another step.
- **FocusMove:** keyboard or gamepad navigation moves focus (Tab, the arrows, the D-pad, a menu's own keys, a player's D-pad, a toolbar's or menu bar's arrows), or moves an item view's current item to another one (a ListView, TreeView, TableView or GridView row or cell; the widget is the view), a TabBar to another tab (the arrows, Home and End) or a Calendar to another date (the widget is the bar or the calendar). A key that leaves the item where it is (Down at the last row) emits nothing. Pointer focus and code focus (a menu focusing its first item as it opens, a dialog focusing its default button, focus returning after a close) do not count.
- **Back:** a back input (Escape, Back, gamepad B) that something consumed: a `ScreenStack` pop, a dialog's reject, a popup's dismissal (emitted before the popup's `dismissByKey()` runs). A back that nothing used goes to `Window::backRequested` instead, and emits no Back.
- **Open and Close:** a dismissible popup (a menu, a dropdown's list) or a dialog opens or closes, or a screen is pushed or leaves the stack. A `popTo` is one Close (for the old top), a `replace` a Close and then an Open. A menu chain closing with its submenus open is one Close, the root's. Tooltips emit nothing.
- **Error:** a text edit the field refused (`TextField::rejected` or `TextEdit::rejected`: a filtered character, the max length, the validator) and a commit that is refused (a NumberField entry that does not evaluate and reverts).

A back that pops a screen is a Back and then that screen's Close; a keyboard menu walk (open from the keyboard, Down, Down, Enter) is Open, FocusMove, FocusMove, Activate, Close. Play both or pick one: the moments are each emitted once, and which ones get a sound is yours to choose.

The signal is emitted on the UI thread, never inside layout or paint (an auto-closed popup's Close comes with its `closed`, after the layout pass), inside a dispatch scope: a handler may run any code, and a widget it removes goes when the scope ends. A custom control emits its own moments with `ctx.emitFeedback(wb::UiFeedback::Activate, this)`.

`Window::focusChanged` reports every change of the focused widget as (old, now), null included, once per change and after it. Use it for a focus highlight that follows the focus across the whole window, or to log where focus went in a test. Removing, hiding or disabling the focused widget reports the change at once, while the widget still exists.
