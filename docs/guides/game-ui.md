# Building a game UI

One runnable program puts animation, effects, skinning, game input and the HUD together, `widgetbox_game_ui` (`examples/game_ui`): a main menu, a server lobby, settings, a loading screen, an in-game HUD over a 3D scene, an inventory with drag and drop, a chat, a pause menu over a blurred scene, and a terminal that lives in the 3D world. It runs on the desktop with SDL_GPU or Vulkan, and on Android and iOS. This guide explains the choices behind it. The example is the reference: each section points at the files and line ranges that show the idea, and the pieces it uses are in the guides it links.

Run it from the build directory:

```sh
build/examples/widgetbox_game_ui                   # SDL_GPU, in a window
build/examples/widgetbox_game_ui --vulkan          # the same game on wb::vulkan (exit code 77 without a device, or in a build without widgetbox::app_vulkan)
build/examples/widgetbox_game_ui --tour            # a scripted walkthrough that logs one "game-tour <step>" line per step
build/examples/widgetbox_game_ui --tour --exit     # the same, stopping when the tour ends (the smoke tests)
build/examples/widgetbox_game_ui --headless        # no GPU: the Context paints, nothing is drawn
```

The flags are in `examples/game_ui/host/options.hpp:4-11`; `--frames <n>` stops after n frames. Keys: WASD move, the left and right arrows turn, dragging with the right mouse button held looks around, Space jump, the left Ctrl key sprints, the left mouse button fires, T or Y chat, E or X the terminal, I or Back the inventory, Escape or Start pauses; the settings' Controls page changes them all. `--vulkan` exists only in a build that has `widgetbox::app_vulkan`; otherwise it logs `game-ui no-vulkan` and exits with 77. On the desktop the theme hot-reloads: save the `game_ui.wbtheme` the app loaded (the working directory's if it has one, else the copy beside the executable, `build/examples/game_ui.wbtheme`) and the look changes within half a second. The source tree's `examples/game_ui/assets/game_ui.wbtheme` reaches that copy when you build (section 7).

The example is split so the library-facing half carries no graphics API. `core/` (the `widgetbox_game_ui_core` library) links `widgetbox::core` only and holds the world, the screens and the flow; its tests run headless. `host/` holds everything that touches SDL, SDL_GPU or Vulkan: the program on `wb::App` (`main.cpp`, `run.cpp`), the scene for each renderer (`scene_sdl3.cpp`, `scene_vulkan.cpp`) and the tour. A game of your own keeps the same line: the UI half knows no renderer.

## 1. The shape of a game UI

One `ScreenStack` holds the screens, and the game is a handful of pushes and pops on it (`examples/game_ui/core/game_ui.hpp:60-66`):

```
Main -> Play -> Loading (1 s of game time) -> HUD (replaces Loading)
Main -> Lobby -> Join -> Loading -> HUD
HUD -> Start or Escape -> Pause -> Resume (pops), Settings (pushes), Quit to menu (popTo main)
HUD or Pause -> Inventory
```

- **The HUD is a screen like the others.** `HudScreen` (`core/screens/hud_screen.cpp:45-206`) is a `Canvas` that places its parts by anchors: the world anchor layer and the transient layer under everything, then the crosshair, the bars, the compass, the minimap, the ammo, the chat, the prompt bar and, on top, the touch controls. It replaces the loading screen when loading finishes (`stack.replace<HudScreen>`, `GameUi::update`, `core/game_ui.cpp:310-311`), so a quit to the menu finds no loading screen under it.
- **Overlays are screens too.** The inventory and the settings screen are pushed over it and cover it: `ScreenStack` hides the screens under a covering top. The pause menu is pushed with `ScreenOptions{.coversBelow = false, .enter = kFade, .exit = kFade, .pauseBelow = true}` (`GameUi::openPause`): it is translucent, so the HUD stays painted under its blurred scrim, frozen (its time scale 0) and taking no input, and it fades in and out while every other screen slides (the stack's one `setTransition`). See "Screen options" below.
- **The HUD keeps its own text size.** The menus follow the system text size where the platform does (Android's font scale, iOS's Dynamic Type); the HUD, laid out for fixed glyphs as games often are, calls `setFixedTextSize(true)` on itself and on its terminal's window root, so neither follows it ([mobile guide](mobile.md), section 16).
- **`GameUi` owns the flow.** It builds the textures once, owns the stack and moves between screens (`core/game_ui.hpp:88-220`). The program talks to it through a few calls: `update(dt)`, `top()`, `hud()`, `finished()` and `routeTerminalPointer()`. The program loads the theme (`App::loadTheme`, section 6).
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

A game has two consumers for one keyboard: the player and the widgets. The example gives it to exactly one of them at a time, with one rule (`core/game_ui.cpp:251-253`):

```cpp
bool GameUi::gameInputActive() const {
    return top() == ScreenId::Hud && hud_ && !hud_->chat().isOpen() && !hud_->terminal().hasFocus();
}
```

The game reads input only while the HUD is the top screen, the chat is closed and the in-world terminal does not have focus. In every other state the UI navigates as usual: the chat's text field gets the keys, the terminal's focused button gets the pad's A, a menu moves its focus. The rest of the ownership follows from that rule:

- **The HUD is the window's modal while it is the top screen** (`syncModal`, `core/game_ui.cpp:187-193`, run when a screen is pushed or popped), so nothing else is focused and a D-pad press does not move an invisible focus ring. It leaves the modal stack when another screen goes over it, so the new screen can take focus; under the translucent pause menu the HUD stays shown, so this pop is what frees the focus (a hidden modal leaves the stack by itself). `leaveHud()` (`core/game_ui.cpp:195-204`) closes the chat, takes focus out of the terminal, cancels its pointers and drops held keys first.
- **Five actions are commands, bound to the HUD's scope** (`addCommands` and `bindHud`, `core/game_ui.cpp:80-128` and `168-185`). `Action::Fire`, `Use`, `Chat`, `Inventory` and `Pause` are each a `wb::Command` with a pad button, moved to `ShortcutScope::of(screen)` when a HUD is pushed, so it fires while the HUD is the modal with nothing focused, or while focus is inside it (the chat's field). Pause is Start, the inventory the pad's Back button, chat Y, fire the right trigger or the touch Fire button, use X. Each command's updater disables it when it does not apply (`actionApplies`): fire, chat and use need `gameInputActive()`. Only Pause has a shortcut, Escape (and `Key::Back`), and the HUD takes Escape itself, whatever is held with it: whatever the player binds, there is a way out of the game. The HUD's prompts are `ButtonPrompt`s with the command's pad button and the action's key, set again when either changes, so a rebound one shows there at once.
- **Every action has an `InputBinding`** (`core/controls.hpp`): a key, a mouse button or a turn of the wheel. `Controls` holds them, and the HUD asks `matches` of each event (`HudScreen::handleBindings`, `core/screens/hud_screen.cpp:342-373`). Keys are bound by their place (`physical`), so W, A, S and D walk with the same fingers on a French keyboard, where the first two print Z and Q. An action that happens at once runs its command on the press; the others are held until the release. A turn of the wheel has no release, so the HUD holds its action for one step, and runs the fire command for Fire, which shoots for a moment as a tap on the touch button does. A key pressed while the chat or a menu has the input is theirs: the HUD does not test it.
- **The settings screen rebinds the keys and the pad buttons** (`core/screens/settings_screen.cpp`). The Controls page has a row per action: a `KeyBindingButton`, and a `BindingButton` for one with a pad button. Activating either captures the next input. The buttons are named after their action, and say their binding, or that they wait for an input, by themselves.
  - *A key* goes to `Controls::bind`. Two actions can't share one: the action that had it has none from then on, its button shows "Not set", and the line above the rows tells both; `Context::announce` says that line aloud. Escape, the pad's Back or 3 s without a press cancels. The buttons take no combinations, since a player holds Shift to sprint and presses E meanwhile, and take the wheel only for what one turn can do.
  - *A pad button* can be Back too (the capture times out after 3 s instead, and the button says so). `CapturedInput::button()` becomes the command's button (`Command::setGamepadButton`); if another action had that button, the two swap. Each `BindingButton` follows its command's `changed` signal.
  - The game saves nothing to disk, so bindings last as long as the `GameUi`. A game that saves them writes `wb::InputBinding::save` and `wb::gamepadButtonName`, and reads back with `wb::InputBinding::parse` and `wb::parseGamepadButton`.
- **A shot fired from a pad rumbles it** (`GameUi::update`): `ctx.rumble(*ctx.activeGamepad(), ...)`, only while a pad is the input family. With no pad, or no platform, nothing happens.
- **The HUD turns what is held into a `PlayerInput`** (`HudScreen::heldInput`, `core/screens/hud_screen.cpp:311-328`): the walking keys and the left stick give `move`, the turning keys and the right stick give `turn`, the mouse gives `look` while Look around is held (at the touch pan's rate), and Fire, Jump (or the touch Jump button) and Sprint give theirs. `GameUi::update` reads it only while `gameInputActive()` is true and calls `releaseInput()` otherwise (`core/game_ui.cpp:319-326`), so a key held while the chat opens cannot stay "down"; and a change of `Controls` lets go of everything too, because the old key's release is no longer its action's.
- **The camera is a touch surface under the HUD** (the camera surface at the top of the `HudScreen` constructor in `core/screens/hud_screen.cpp`). A `Panel` tagged `camera` fills the screen under everything and carries two recognisers: a one-finger `PanRecognizer` (a drag looks around, 0.005 rad per unit, a drag down looks down) and a `PinchRecognizer` (zoom: the field of view narrows by the pinch's scale over its last value, since `PinchGesture::scale` is cumulative from 1). A finger that lands on the stick, a button or the chat never reaches them (those consume their Down), so the stick and the camera work at once with two fingers. The recognisers ignore the mouse (`setAcceptsMouse(false)`): it looks around while its bound button is held, in `HudScreen::handleEvent`, so the left button stays free to fire and to click the terminal; and the look and zoom are applied only while `gameInputActive()` is true. The surface must stay clear: the theme has a rule `Panel.camera { background: transparent; border-width: 0; padding: 0; radius: 0 }` (`assets/game_ui.wbtheme:197`), without which a `Panel` paints an opaque surface over the whole scene. The [gestures guide](gestures.md) explains the arbitration: the camera's pan and pinch are linked, so a second finger during a look starts the zoom and the look continues.
- **The world keeps ticking while the HUD is the top screen**, even with the chat open or the terminal focused; only the player's input is gated. An online game does not stop for chat. Pausing (the HUD no longer being the top screen) freezes it, because `update` returns before `world_.update` (`core/game_ui.cpp:313-316`); the pause menu's `pauseBelow` freezes the HUD's own widgets (its ticks, animations and transitions) the same way. `dt` is clamped to `GameWorld::kMaxDt`, so a resume from the background cannot jump the clock.
- **Android's system Back is bound to pause** (`Key::Back`, `core/game_ui.cpp:173`), and the HUD does not pop, so a Back on the HUD opens the pause menu instead of falling through to the system action ([mobile guide](mobile.md), section 6).

Tests: `tests/examples/game_ui/test_input.cpp` drives each state with queued events.

## 3. Hosting: `wb::App` with your scene under the UI

`wb::App` owns the window, the GPU device and the loop. Your game gives it a scene (what lies under the UI), a step, and a look at the events before the UI gets them. That is the whole host, and the example's is the same (`host/run.cpp`). On SDL's renderer:

```cpp
int playOnSdlGpu(World& world) {
    wb::App app(wb::AppOptions{.title = "My game", .gpuDebug = kDebugBuild, .keepAwake = true});
    wb::sdl3::Renderer* renderer = app.renderer();  // null in a headless App

    // The UI: a score over the world, and a terminal that stands in it.
    auto& score = app.window().root().add<wb::Counter>();
    wb::WorldScreen terminal(app.context(), {.size = {320, 200}});
    terminal.content().add<wb::Button>("Open gate").onClick([&] { world.openGate(); });

    // The world, under the UI.
    if (renderer) {
        renderer->setWorldScreen(terminal);
        renderer->setScene(app.window().id(), {
            .prepare = [&](std::uint32_t w, std::uint32_t h) { world.resize(renderer->device(), w, h); },
            .record = [&](const wb::sdl3::SceneFrame& f) {
                world.draw(f.cmd, f.color, f.renderer.worldTexture(terminal.window().id()));
            },
            .deviceLost = [&] { world.release(); },
        });
    }

    // The loop.
    app.setEventFilter([&](const SDL_Event& e) {
        return e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && world.click(e.button.x, e.button.y);
    });
    app.setUpdateHandler([&](double dt) {
        world.update(std::min(dt, 0.1));
        score.setValue(world.score());
        if (world.over()) app.quit();
    });
    app.setContinuous(true);
    const int code = app.run();
    world.release();  // the App still has its device
    return code;
}
```

On Vulkan, with `widgetbox::app_vulkan` linked ([Vulkan guide](vulkan.md), section 9), only the renderer's part differs:

```cpp
int playOnVulkan(World& world) {
    wb::App app(wb::AppOptions{.title = "My game",
                               .keepAwake = true,
                               .renderer = wb::vulkan::appRenderer({.validation = kDebugBuild})});
    wb::vulkan::Device* device = wb::vulkan::deviceOf(app);  // both null in a headless App
    wb::vulkan::Presenter* presenter = wb::vulkan::presenterOf(app);

    // The UI: a score over the world, and a terminal that stands in it.
    auto& score = app.window().root().add<wb::Counter>();
    wb::WorldScreen terminal(app.context(), {.size = {320, 200}});
    terminal.content().add<wb::Button>("Open gate").onClick([&] { world.openGate(); });

    // The world, under the UI.
    if (presenter) {
        presenter->setWorldScreen(terminal);
        presenter->setScene(app.window().id(), {
            .prepare = [&](VkExtent2D size) { world.resize(*device, size); },
            .record = [&](const wb::vulkan::SceneFrame& f) {
                world.draw(f, f.presenter.worldTexture(terminal.window().id()));
            },
            .deviceLost = [&] { world.release(); },
        });
    }

    // The loop.
    app.setEventFilter([&](const SDL_Event& e) {
        return e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && world.click(e.button.x, e.button.y);
    });
    app.setUpdateHandler([&](double dt) {
        world.update(std::min(dt, 0.1));
        score.setValue(world.score());
        if (world.over()) app.quit();
    });
    app.setContinuous(true);
    const int code = app.run();
    if (presenter) presenter->waitIdle();
    world.release();  // the App still has its device
    return code;
}
```

What the listings leave out:

- **Includes:** `<algorithm>`, `<cstdint>`, `<SDL3/SDL.h>`, and from `widgetbox/`: `app.hpp`, `hud.hpp`, `main.hpp`, `widgets.hpp` and `world_screen.hpp`, with `sdl3.hpp` for the first listing and `app_vulkan.hpp` for the second. The file with `main` includes `main.hpp`, which phones need.
- **Linking:** `widgetbox::sdl3` for the first, `widgetbox::app_vulkan` for the second ([Vulkan guide](vulkan.md), section 9).
- **`main`:** `int main(int, char**) { World world; return playOnSdlGpu(world); }`.
- **`kDebugBuild` and `World`** are yours. `World` is the game. `resize` makes what it draws with, such as a depth buffer. `prepare` calls it in every frame, so it returns at once when the size is the one it has. `draw` records the game's passes. `release` destroys its GPU objects, and may be called twice.

Both listings are compiled and run by the tests (`tests/sdl3/gpu/test_gpu_game_ui_guide.cpp`, `tests/app_vulkan/test_game_ui_guide.cpp`).

- **The scene.** The renderer owns the image, at the window's size in pixels, and shows it under the UI in place of the window's background. `prepare` runs first in each frame, with that size. `record` gets the frame's command buffer and the image; a window that has no swapchain image in a frame gets none. On Vulkan the image arrives in `COLOR_ATTACHMENT_OPTIMAL`, and must be left in it. The comments of `sdl3::Scene` and `vulkan::Scene` list what a callback may do.
- **The order is world screens, scene, UI.** So the terminal's quad and a menu's backdrop blur both show the current frame.
- **The step.** `setUpdateHandler` runs before each `Context::update`, with the real seconds since its last call. `setContinuous(true)` draws a frame in every step of the loop. While no window can be seen (minimised, say) the App draws nothing and sleeps until an event or a timer, so the game stands still, and the next `dt` is all of that time: clamp it. In the background of a phone the handler does not run at all ([windows guide](windows.md), "The loop of a game").
- **The filter.** `setEventFilter` sees SDL's events before the UI does. Returning true keeps a press, a motion or a key from it (section 5 uses this for the terminal). The game is asked first, so where a button lies over the world, look at the UI before you take a click: `HudScreen::controlAt` does that with `Window::widgetAt`.
- **An old depth buffer on Vulkan** may still be in use by an earlier frame when the size changes. Keep it until the frame slot that used it comes round again (`SceneFrame::slot`), or call `presenter->waitIdle()` before you destroy it. SDL defers a release by itself.
- **Your GPU objects.** `deviceLost` runs while the old device still exists: destroy them there and make them again in the next `prepare`. Destroy them before the App too. On Vulkan call `waitIdle()` first; SDL waits by itself.
- **No renderer.** A headless App (`AppOptions::headless`, or `WIDGETBOX_APP_HEADLESS=1` in the environment) has none: `app.renderer()`, `deviceOf(app)` and `presenterOf(app)` are null, and the game runs without its scene. `app.renderer()` is null on Vulkan too. The App's constructor throws `std::runtime_error` when there is no usable GPU, on Vulkan `wb::vulkan::Unavailable`, which derives from it; the example then goes on headless, or ends with 77 (`run`, `host/run.cpp`).

**y-up on SDL_GPU.** Vulkan's clip space has y down; SDL_GPU's has y up on every backend (SDL flips the Vulkan viewport itself). The SDL scene therefore flips y in its uniforms only (`sdlClip`, `host/scene_sdl3.cpp:27-34`) and draws counter-clockwise faces front with back-face culling. `projectPoint` and the camera's rays keep the Vulkan convention, which is the one WidgetBox's UI uses, so anchors and clicks need no flip.

### Embedding without the App

An engine that has its own device, window and loop keeps them, and WidgetBox draws into its frame: with a borrowing `wb::sdl3::Renderer` ([embedding guide](embedding-sdl3.md), section 2) or an embedded `wb::vulkan::Renderer` ([Vulkan guide](vulkan.md), sections 3, 7 and 8). `setScene` and `setWorldScreen` are not for these: you draw the scene, own the terminal's texture and pick the order.

- **SDL_GPU:** `Context::update`, `Context::prepareFrame()`, then your command buffer: your scene pass, `setTarget` for the main window (with `sceneTexture`, so a backdrop blur shows this frame's scene) and for the terminal's texture, `Context::render()`, submit, and `markRendered()` on the terminal. `render()` draws every target at once, so a scene pass before it samples the terminal of the frame before.
- **Vulkan:** `Context::update`, `Context::render()`, `takeFrame()`, then `prepare`, `renderToImage` for the terminal, your scene pass, and `draw` in your last pass. Here the terminal is current, but `prepare` makes the blurs before your scene pass, so with this order they show the scene of the frame before.

On an in-world screen or a blurred backdrop, a difference of one frame is hard to see. You also take over what the App does: the lifecycle, the native module, surfaces that go and come back, and rotation ([mobile guide](mobile.md), sections 3 and 17).

## 4. One camera for the scene and the HUD

The scene and the HUD must agree on where a point is, or the name plates float next to the enemies. The example has one `Camera` (`core/math.hpp:30-41`) and builds everything from it:

- `Camera::viewProj(viewport)` is the scene's matrix; the shaders use it.
- `projectPoint(viewProj, point, viewport)` (`core/math.cpp:111-124`) is the HUD's. It divides by `|w|`, so a point behind the camera keeps its side and says `behind = true`; a point that cannot be projected, or comes out non-finite, is `nullopt` and its anchor hides. `distance` is the view depth, which drives distance fade.
- `makeProjector(camera, viewportFn)` (`core/math.cpp:127-132`) wraps it as the `wb::WorldProjector` the anchor and transient layers take. It reads the camera and the viewport at each call, so a window resize or a camera move needs no rebuild. The HUD passes `window()->layoutSize()` as the viewport (`core/screens/hud_screen.cpp:53-56`).

Because the projection is a fraction of the window, the 3D view must fill the window, as it does here; if yours fills part of it, map your fraction into the window's (the [HUD guide](hud.md), section 1).

`HudScreen::sync` (`core/screens/hud_screen.cpp:248-309`) is the per-frame order: set the bars and counters, move the minimap and compass to the player, move each plate with `setAnchorPosition`, `reproject()`, spawn damage numbers and flash the crosshair's hit marker, `reproject()` the transients, then set the crosshair's spread from ground speed. The world's coordinates are x/z on the ground with y up, so the minimap and compass get `(x, z)`; see the [HUD guide](hud.md), section 5, for the plane convention.

The **crosshair** is `wb::Crosshair` (`include/widgetbox/crosshair.hpp`), a centred, screen-anchored widget with four shapes, a spread for weapon bloom and a hit marker. The HUD places it on the middle of the window (`core/screens/hud_screen.cpp:130-132`) and drives it from `sync`.

## 5. The in-world terminal: render to texture and ray input

The terminal is a `wb::WorldScreen` (`HudScreen::buildTerminal`, `core/screens/hud_screen.cpp:220-240`): a 320 x 200 window of widgets (a title, a status label, an "Open gate" button) rendered at 2 pixels per unit, so its texture is 640 x 400 (`pixelSize()`). The renderer sizes its texture from `pixelSize()` and follows it, so a larger user scale or a different `pixelsPerUnit` cannot clip it.

**Render.** `setWorldScreen(terminal)` on the renderer (or, on Vulkan, on the Presenter) is all it takes. The renderer owns the texture, draws the screen into it when its content changed, before the scene, and makes another when the size changes. The scene asks for it in every `record` with `worldTexture(terminal.window().id())` and samples it on a quad; it is null until the screen was drawn. The example calls `setWorldScreen` in every step, because each session has a new terminal; setting the same one again changes nothing. A destroyed screen is forgotten by itself.

**Ray input.** The program turns a mouse or finger event into a camera ray (`Camera::rayThrough`), the world turns the ray into the terminal's uv (`GameWorld::hitTerminal`, `core/world.cpp:154-164`: a ray-quad intersection, with u across and v down in `Projection::viewport`'s convention), and `GameUi::routeTerminalPointer` feeds the uv to the screen. `routeTerminalRay` (`host/main.cpp:53-59`) is those three steps, and `routeTerminalEvent` (`host/main.cpp:61-86`) is the App's event filter (`setEventFilter`, `host/run.cpp`): it turns the mouse's motion and left button, and each finger's down, motion, up and cancel, into that call, naming the pointer (`TerminalPointer`: the mouse, or a finger by its SDL id). `routeTerminalPointer` (`core/game_ui.cpp:264-302`) holds at most one press and remembers whose it is:

- A press whose ray hits sends `pointerMove(uv)` and `pointerDown()` and, if the screen does not have focus yet, closes the chat, releases the held input and calls `enterFocus()`. From then on `gameInputActive()` is false and the game gives up the keyboard, so Escape or B leaves the terminal and the game has input again.
- That pointer's motion and release are the terminal's wherever they land. A release off the quad still ends the press, so a button is never stuck.
- Everything else is the main window's, even over the quad: a press that misses, the motion and release of a press the terminal did not take (so letting go of the fire button over the terminal stops firing, and the touch stick dragged across it lets go), and every other pointer's events while the terminal holds a press (so a second finger's lift is never taken for the terminal's). The mouse's motion with no press held moves the terminal's hover (a miss is `pointerMove(nullopt)`, a Leave) and still reaches the main window.
- It returns true when the terminal took the event; the filter then returns true, and the main window does not get it. Presses over a HUD control (the touch controls with their hit slop, the open chat, as `Window::widgetAt` finds them) are a miss for the terminal (`HudScreen::controlAt`, `core/screens/hud_screen.cpp:212-218`), so the Fire button over the terminal still fires.

`enterFocus()` redirects the keyboard and gamepad input to the screen (`Context::redirectInput`), which is why E or X with the player near the terminal (`HudScreen::kTerminalReach`) is "use". Text input and IME for a world screen are not routed; the example's terminal has none.

## 6. Skins, animation and effects as theme data

The look is `assets/game_ui.wbtheme` (198 lines), loaded with `app.loadTheme("game_ui.wbtheme")`, so one name works on every platform (`play`, `host/run.cpp`; section 7). The call comes after `GameUi` is made, which sets the resolver for the theme's textures. Its header documents the tags the screens apply (`assets/game_ui.wbtheme:1-27`). The code names a widget; the theme decides what it looks like:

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

The theme is an asset, and a phone has no working directory to put it in. `wb_add_app(... ASSETS <dir>)` is how the files under `<dir>` reach `wb::sdl3::readFile` and `App::loadTheme` by relative path on every platform. The example's target (`examples/CMakeLists.txt:27-31`):

```cmake
wb_add_app(widgetbox_game_ui SOURCES ... BUNDLE_ID org.widgetbox.gameui
           ASSETS ${CMAKE_CURRENT_SOURCE_DIR}/game_ui/assets)
```

`assets/` holds `game_ui.wbtheme` and the compiled scene shaders under `shaders/` (`<source>.spv`, `.msl` and `.dxil`); the scenes read the shaders as `readFile("shaders/scene_sdl.vert.spv")` and so on.

| Platform | What `ASSETS` does |
|---|---|
| Desktop | `<dir>` is copied next to the executable (`cmake/WidgetBoxApp.cmake`, the desktop branch of `wb_add_app`) by the target `<t>_assets` whenever an asset changes, and by a POST_BUILD step on each relink. `readFile` tries the working directory first and then the executable's directory (`src/sdl3/platform.cpp:68-78`) |
| iOS | Each file is a bundle resource and keeps its relative directory under `Resources` |
| Android | APK assets, declared in Gradle, not CMake: the app's entry in `wbApps` gets `assets: '<dir>'`, which `platform/android/app/build.gradle:95-99` adds to `sourceSets.main.assets.srcDirs`. Gradle merges assets before the native build, so CMake cannot feed it |

On Android and iOS a relative path that SDL does not know as a file is tried as an APK asset or a bundle resource, which is what lets one `readFile("game_ui.wbtheme")` work everywhere. The [mobile guide](mobile.md), section 2, has the details and the steps for your own Gradle project. An `ASSETS` directory that does not exist is a configure error that names the target.

**Hot reload is desktop only.** `App::loadTheme` finds `game_ui.wbtheme` in `readFile`'s order (the working directory, then beside the executable) and watches it, so saving *that* file reloads the theme, and each reload's diagnostics are logged. The copy beside the executable is refreshed from `examples/game_ui/assets/` only by a build, so to see edits live without building, edit that copy (or run from a directory holding your own `game_ui.wbtheme`) and carry the changes back to the source tree; a build that sees a changed source asset, or a relink, copies the whole source directory over it, so edits to any copied file are lost then. On a phone the App turns the watch off: the theme is read once from the package and does not change. (`GameUiOptions::themePath` and `themeText`, `core/game_ui.hpp:36-47`, are for a Context without an App, as in the tests.)

**Limits of the desktop copy.** `ASSETS` copies into the executable's directory, and apps built into one output directory share it: two apps with a same-named asset overwrite each other's copy (the last copy wins), so give each app's assets distinct names or a subdirectory of their own. There is no install rule: an installed app does not get its assets, so install them beside the executable yourself.

## 8. Mobile: lifecycle, rotation, touch controls and presets

The same program runs on phones, with these pieces ([mobile guide](mobile.md), sections 3, 5 and 12):

- **Lifecycle.** The App handles it, on both renderers: in the background it stops drawing, waits for the GPU, suspends the Context and stops calling the update handler; on the return it resumes, with the same screen and focus, and no texture of yours or of the UI's is made again. (On Android each HOME also brings `LowMemory`, for which the App frees the textures of effect layers; the next frame draws them anew.) The example only listens (`setLifecycleHandler`, `host/run.cpp`), to log `game-ui suspended screen=<s>` and `game-ui resumed screen=<s> focus=<w>`, and `game-ui frame-after-resume` after the first scene drawn since.
- **The native module.** The App brings it: the system text size and reduced motion, the phone keyboard, the display density as the window's scale, and on Android the wait through an activity re-creation. After one the App logs `wb::App: activity re-created` and goes on in the new activity, on a new surface. When Android resumes the new surface before SDL has seen the pause, SDL sends no lifecycle events; the App then goes through a background and a foreground itself and logs `wb::App: the re-creation's pause was cancelled`. The Android smoke makes both happen.
- **A surface that goes.** Android takes the window's surface away around HOME and a re-creation. Both renderers skip their frames without one and draw again on the new one. The game has no code for it.
- **Rotation.** A rotation is a new pixel size and new safe insets, and the UI lays out again with no code. The scene gets the new size in its next `prepare`. The tour's `resized` step checks it. In landscape on Android the picture has to be turned for the panel; only the Vulkan renderer can save the compositor that work ([mobile guide](mobile.md), section 3). With `--vulkan` the example logs `game-ui swapchain extent=<w>x<h> transform=<name>` when either changes, from `Presenter::extent()` and `Presenter::transform()`: `ROTATE_90` or `ROTATE_270` means that the Presenter draws the picture turned. The Android emulator does this in landscape; nobody has looked at the turned picture yet, and no phone has run it.
- **Camera gestures.** One finger on empty HUD space looks, two pinch to zoom (section 2); desktop and iOS tours log `game-tour hud camera ...`, and the Android tour runs `hud lifecycle resized camera fired`, with the camera after the lifecycle and rotation steps so the HOME and rotation flow is unchanged.
- **Touch controls.** `TouchControls` holds a `VirtualStick` (driving the virtual pad's left stick, so it also moves focus in menus), a Fire `TouchButton` (its press runs the fire command, as a real pad's trigger does) and a Jump `TouchButton` (`core/screens/hud_screen.cpp:183-201`). Fire and Jump sit side by side under the right thumb with `Slide::Transfer`, so the thumb slides from one to the other without lifting, and each has a 12-unit hit slop. The stick keeps both axes (`StickAxes::Both`): the player strafes as well as walks. Fire stays digital: the weapon fires or not, so an analog trigger axis would add nothing. They show only in the Touch input family. `wb::App` starts in it on a phone, so the controls are there at once; a real gamepad button or a hardware key switches it away and they hide, until the next touch.
- **Presets.** The settings screen's "Scale preset" row calls `ctx.setScalePreset` with `desktop()`, `tv()`, `handheld()` or `phone()` (`core/screens/settings_screen.cpp:104-113`), and the UI scale slider multiplies `userScale`. The phone preset gives 48-unit minimum targets, and every screen is checked against it: the lobby's table has a fixed preferred height so the filter row does not get squeezed below the minimum.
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
